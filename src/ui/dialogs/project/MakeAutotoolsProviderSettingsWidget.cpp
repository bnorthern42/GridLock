/**
 * @file MakeAutotoolsProviderSettingsWidget.cpp
 * @brief Embeddable GNU Make & Autotools settings widget implementation.
 */

#include "MakeAutotoolsProviderSettingsWidget.hpp"

#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/project/MakeAutotoolsDetector.hpp"
#include "../../../core/project/MakeAutotoolsRunner.hpp"
#include "../../utils/FileDialogHelper.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {

QString categoryLabel(core::AutotoolsOptionCategory c) {
  switch (c) {
    case core::AutotoolsOptionCategory::Feature: return QStringLiteral("Feature");
    case core::AutotoolsOptionCategory::Package: return QStringLiteral("Package");
    case core::AutotoolsOptionCategory::EnvVar: return QStringLiteral("Env Var");
    case core::AutotoolsOptionCategory::Standard:
    default: return QStringLiteral("Standard");
  }
}

QString formatEnvMap(const QMap<QString, QString>& env) {
  QStringList parts;
  for (auto it = env.constBegin(); it != env.constEnd(); ++it) {
    const QString v = it.value();
    if (v.contains(QLatin1Char(' '))) {
      parts.append(QStringLiteral("%1=\"%2\"").arg(it.key(), v));
    } else {
      parts.append(QStringLiteral("%1=%2").arg(it.key(), v));
    }
  }
  return parts.join(QLatin1Char(' '));
}

QMap<QString, QString> parseEnvOverrides(const QString& raw) {
  QMap<QString, QString> out;
  for (const QString& token : core::MakeAutotoolsDetector::splitCommandArgs(raw)) {
    const int eq = token.indexOf(QLatin1Char('='));
    if (eq > 0) {
      out.insert(token.left(eq).trimmed(), token.mid(eq + 1));
    }
  }
  return out;
}

bool parseBoolOpt(const QHash<QString, QString>& opts, const QString& key, bool fallback) {
  if (!opts.contains(key)) return fallback;
  const QString v = opts.value(key).trimmed().toLower();
  if (v == QLatin1String("true") || v == QLatin1String("1") || v == QLatin1String("yes")) return true;
  if (v == QLatin1String("false") || v == QLatin1String("0") || v == QLatin1String("no")) return false;
  return fallback;
}

}  // namespace

MakeAutotoolsProviderSettingsWidget::MakeAutotoolsProviderSettingsWidget(const QString& workspaceRoot,
                                                                         const QString& targetPath,
                                                                         QWidget* parent)
    : QWidget(parent),
      m_workspaceRoot(workspaceRoot.trimmed()),
      m_targetPath(targetPath.trimmed()) {
  setObjectName(QStringLiteral("MakeAutotoolsProviderSettingsWidget"));
  setupUi();
  m_tools = core::MakeAutotoolsRunner::detectTools();
  applyWorkspaceSettingsToUi(core::MakeAutotoolsDetector::loadWorkspaceSettings(m_workspaceRoot));
  refreshProjectState();
}

void MakeAutotoolsProviderSettingsWidget::applyThemeStyle() {
  if (!m_configStatusView) return;
  const auto pal = core::ThemeManager::activePalette();
  m_configStatusView->setStyleSheet(
      QStringLiteral(
          "QPlainTextEdit#makeAutotoolsConfigStatusView { "
          "background-color: %1; color: %2; border: 1px solid %3; "
          "border-radius: 3px; padding: 4px 6px; font-family: %4; } "
          "QPlainTextEdit#makeAutotoolsConfigStatusView:focus { "
          "border: 1.5px solid %5; }")
          .arg(pal.inputHex, pal.textHex, pal.borderHex,
               core::ThemeManager::codeFontCssStack(), pal.accentHex));
}

bool MakeAutotoolsProviderSettingsWidget::isWorkspaceTrusted() const {
  const QString root = !m_detection.projectRoot.isEmpty() ? m_detection.projectRoot : m_workspaceRoot;
  return core::MakeAutotoolsRunner::checkWorkspaceTrust(root);
}

void MakeAutotoolsProviderSettingsWidget::setupUi() {
  auto* rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 2, 0, 2);
  rootLayout->setSpacing(6);

  auto* headerRow = new QHBoxLayout();
  m_modeBadge = new QLabel(tr("Mode: None"), this);
  m_modeBadge->setObjectName(QStringLiteral("makeAutotoolsModeBadge"));
  m_modeBadge->setAccessibleName(tr("Make and Autotools project mode"));
  m_rootLabel = new QLabel(this);
  m_rootLabel->setObjectName(QStringLiteral("makeAutotoolsRootLabel"));
  m_rootLabel->setWordWrap(true);
  m_rootLabel->setMinimumWidth(0);
  m_rootLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  headerRow->addWidget(m_modeBadge);
  headerRow->addWidget(m_rootLabel, 1);
  rootLayout->addLayout(headerRow);

  auto* cfgForm = new QFormLayout();
  cfgForm->setSpacing(6);
  auto* buildDirRow = new QHBoxLayout();
  m_buildLayoutCombo = new QComboBox(this);
  m_buildLayoutCombo->setObjectName(QStringLiteral("makeAutotoolsBuildLayoutCombo"));
  m_buildLayoutCombo->setAccessibleName(tr("Build directory layout preset"));
  m_buildLayoutCombo->addItem(tr("Out-of-Tree (VPATH)"), QStringLiteral("vpath"));
  m_buildLayoutCombo->addItem(tr("In-Tree"), QStringLiteral("intree"));
  m_buildLayoutCombo->addItem(tr("Custom"), QStringLiteral("custom"));
  m_buildDirEdit = new QLineEdit(this);
  m_buildDirEdit->setObjectName(QStringLiteral("makeAutotoolsBuildDirEdit"));
  m_buildDirEdit->setAccessibleName(tr("Build directory path"));
  m_buildDirEdit->setPlaceholderText(tr("build (out-of-tree VPATH) or . (in-tree)"));
  m_buildDirBrowseBtn = new QPushButton(tr("Browse..."), this);
  m_buildDirBrowseBtn->setObjectName(QStringLiteral("makeAutotoolsBuildDirBrowseBtn"));
  m_buildDirBrowseBtn->setAccessibleName(tr("Browse for build directory"));
  buildDirRow->addWidget(m_buildLayoutCombo);
  buildDirRow->addWidget(m_buildDirEdit, 1);
  buildDirRow->addWidget(m_buildDirBrowseBtn);
  cfgForm->addRow(tr("Build Directory:"), buildDirRow);

  auto* makeOptsRow = new QHBoxLayout();
  m_makefileEdit = new QLineEdit(this);
  m_makefileEdit->setObjectName(QStringLiteral("makeAutotoolsMakefileEdit"));
  m_makefileEdit->setAccessibleName(tr("Makefile override path"));
  m_makefileEdit->setPlaceholderText(tr("Default Makefile / GNUmakefile"));
  m_jobsSpin = new QSpinBox(this);
  m_jobsSpin->setObjectName(QStringLiteral("makeAutotoolsJobsSpin"));
  m_jobsSpin->setAccessibleName(tr("Parallel make jobs"));
  m_jobsSpin->setRange(0, 256);
  m_jobsSpin->setSpecialValueText(tr("Auto"));
  m_traceCheck = new QCheckBox(tr("--trace"), this);
  m_traceCheck->setObjectName(QStringLiteral("makeAutotoolsTraceCheck"));
  m_traceCheck->setAccessibleName(tr("Enable GNU Make trace output"));
  m_dryRunCheck = new QCheckBox(tr("-n (Dry Run)"), this);
  m_dryRunCheck->setObjectName(QStringLiteral("makeAutotoolsDryRunCheck"));
  m_dryRunCheck->setAccessibleName(tr("Enable GNU Make dry run mode"));
  makeOptsRow->addWidget(m_makefileEdit, 1);
  makeOptsRow->addWidget(new QLabel(tr("Jobs (-j):"), this));
  makeOptsRow->addWidget(m_jobsSpin);
  makeOptsRow->addWidget(m_traceCheck);
  makeOptsRow->addWidget(m_dryRunCheck);
  cfgForm->addRow(tr("Makefile / Flags:"), makeOptsRow);

  m_varsEdit = new QLineEdit(this);
  m_varsEdit->setObjectName(QStringLiteral("makeAutotoolsVarsEdit"));
  m_varsEdit->setAccessibleName(tr("Make variable overrides"));
  m_varsEdit->setPlaceholderText(tr("e.g. V=1 CFLAGS=\"-O2 -g\""));
  cfgForm->addRow(tr("Make Variables:"), m_varsEdit);
  rootLayout->addLayout(cfgForm);

  m_tabs = new QTabWidget(this);
  m_tabs->setObjectName(QStringLiteral("makeAutotoolsTabs"));

  auto* targetsTab = new QWidget(m_tabs);
  auto* targetsLayout = new QVBoxLayout(targetsTab);
  targetsLayout->setContentsMargins(6, 6, 6, 6);
  auto* filterRow = new QHBoxLayout();
  m_targetFilterEdit = new QLineEdit(targetsTab);
  m_targetFilterEdit->setObjectName(QStringLiteral("makeAutotoolsTargetFilterEdit"));
  m_targetFilterEdit->setAccessibleName(tr("Filter Make targets"));
  m_targetFilterEdit->setPlaceholderText(tr("Filter targets by name..."));
  filterRow->addWidget(m_targetFilterEdit, 1);
  targetsLayout->addLayout(filterRow);

  auto* targetActionsRow = new QHBoxLayout();
  m_introspectBtn = new QPushButton(tr("Introspect (make -rRp -n)"), targetsTab);
  m_introspectBtn->setObjectName(QStringLiteral("makeAutotoolsIntrospectBtn"));
  m_introspectBtn->setAccessibleName(tr("Introspect Make database"));
  m_introspectBtn->setToolTip(
      tr("Runs GNU Make database dump (make -rRp -n). Requires a trusted workspace because GNU Make "
         "still runs '+' and $(MAKE) recipe lines during -n."));
  m_probeBtn = new QPushButton(tr("Check (-q)"), targetsTab);
  m_probeBtn->setObjectName(QStringLiteral("makeAutotoolsProbeBtn"));
  m_probeBtn->setAccessibleName(tr("Check whether selected Make target is up to date"));
  m_buildBtn = new QPushButton(tr("Build Selected Goal"), targetsTab);
  m_buildBtn->setObjectName(QStringLiteral("makeAutotoolsBuildBtn"));
  m_buildBtn->setAccessibleName(tr("Build selected Make goal"));
  targetActionsRow->addWidget(m_introspectBtn);
  targetActionsRow->addWidget(m_probeBtn);
  targetActionsRow->addWidget(m_buildBtn);
  targetActionsRow->addStretch(1);
  targetsLayout->addLayout(targetActionsRow);

  m_targetsTable = new QTableWidget(0, 4, targetsTab);
  m_targetsTable->setObjectName(QStringLiteral("makeAutotoolsTargetTable"));
  m_targetsTable->setAccessibleName(tr("Discovered Make targets table"));
  m_targetsTable->setHorizontalHeaderLabels({tr("Target"), tr("Kind"), tr("Source"), tr("Location")});
  m_targetsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_targetsTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_targetsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_targetsTable->horizontalHeader()->setStretchLastSection(true);
  m_targetsTable->setMinimumHeight(110);
  m_targetsTable->setMaximumHeight(180);
  targetsLayout->addWidget(m_targetsTable);
  m_tabs->addTab(targetsTab, tr("Make Targets"));

  auto* autoTab = new QWidget(m_tabs);
  auto* autoLayout = new QVBoxLayout(autoTab);
  autoLayout->setContentsMargins(6, 6, 6, 6);
  auto* reconfRow = new QHBoxLayout();
  m_autoreconfBtn = new QPushButton(tr("Run autoreconf"), autoTab);
  m_autoreconfBtn->setObjectName(QStringLiteral("makeAutotoolsAutoreconfBtn"));
  m_autoreconfBtn->setAccessibleName(tr("Run autoreconf install"));
  m_forceCheck = new QCheckBox(tr("--force"), autoTab);
  m_forceCheck->setObjectName(QStringLiteral("makeAutotoolsForceCheck"));
  m_forceCheck->setAccessibleName(tr("Pass --force to autoreconf"));
  m_symlinkCheck = new QCheckBox(tr("--symlink"), autoTab);
  m_symlinkCheck->setObjectName(QStringLiteral("makeAutotoolsSymlinkCheck"));
  m_symlinkCheck->setAccessibleName(tr("Pass --symlink to autoreconf"));
  reconfRow->addWidget(m_autoreconfBtn);
  reconfRow->addWidget(m_forceCheck);
  reconfRow->addWidget(m_symlinkCheck);
  reconfRow->addStretch();
  autoLayout->addLayout(reconfRow);

  auto* helpRow = new QHBoxLayout();
  m_helpBtn = new QPushButton(tr("Load ./configure --help"), autoTab);
  m_helpBtn->setObjectName(QStringLiteral("makeAutotoolsHelpBtn"));
  m_helpBtn->setAccessibleName(tr("Load configure help options"));
  m_helpRecursiveCheck = new QCheckBox(tr("--help=recursive"), autoTab);
  m_helpRecursiveCheck->setObjectName(QStringLiteral("makeAutotoolsHelpRecursiveCheck"));
  m_helpRecursiveCheck->setAccessibleName(tr("Query recursive configure help for subpackages"));
  helpRow->addWidget(m_helpBtn);
  helpRow->addWidget(m_helpRecursiveCheck);
  helpRow->addStretch();
  autoLayout->addLayout(helpRow);

  m_optionsTable = new QTableWidget(0, 4, autoTab);
  m_optionsTable->setObjectName(QStringLiteral("makeAutotoolsOptionsTable"));
  m_optionsTable->setAccessibleName(tr("Autotools configure options table"));
  m_optionsTable->setHorizontalHeaderLabels({tr("Option / Env"), tr("Category"), tr("Description"), tr("Value")});
  m_optionsTable->horizontalHeader()->setStretchLastSection(true);
  m_optionsTable->setMaximumHeight(130);
  autoLayout->addWidget(m_optionsTable);

  auto* cfgArgsForm = new QFormLayout();
  m_configureArgsEdit = new QLineEdit(autoTab);
  m_configureArgsEdit->setObjectName(QStringLiteral("makeAutotoolsConfigureArgsEdit"));
  m_configureArgsEdit->setAccessibleName(tr("Extra configure arguments"));
  m_configureArgsEdit->setPlaceholderText(tr("e.g. --prefix=/usr/local --enable-mpi"));
  m_configureEnvEdit = new QLineEdit(autoTab);
  m_configureEnvEdit->setObjectName(QStringLiteral("makeAutotoolsConfigureEnvEdit"));
  m_configureEnvEdit->setAccessibleName(tr("Configure environment variable overrides"));
  m_configureEnvEdit->setPlaceholderText(tr("e.g. CC=mpicc CXX=mpicxx CFLAGS=\"-O2 -g\""));
  cfgArgsForm->addRow(tr("Configure Args:"), m_configureArgsEdit);
  cfgArgsForm->addRow(tr("Configure Env:"), m_configureEnvEdit);
  autoLayout->addLayout(cfgArgsForm);

  auto* cfgBtnRow = new QHBoxLayout();
  m_showConfigBtn = new QPushButton(tr("Show config.status --config"), autoTab);
  m_showConfigBtn->setObjectName(QStringLiteral("makeAutotoolsShowConfigBtn"));
  m_showConfigBtn->setAccessibleName(tr("Show config.status recorded configure flags"));
  m_recheckBtn = new QPushButton(tr("Run config.status --recheck"), autoTab);
  m_recheckBtn->setObjectName(QStringLiteral("makeAutotoolsRecheckBtn"));
  m_recheckBtn->setAccessibleName(tr("Run config.status recheck"));
  m_configureBtn = new QPushButton(tr("Configure"), autoTab);
  m_configureBtn->setObjectName(QStringLiteral("makeAutotoolsConfigureBtn"));
  m_configureBtn->setAccessibleName(tr("Run ./configure in selected build directory"));
  cfgBtnRow->addWidget(m_showConfigBtn);
  cfgBtnRow->addWidget(m_recheckBtn);
  cfgBtnRow->addStretch();
  cfgBtnRow->addWidget(m_configureBtn);
  autoLayout->addLayout(cfgBtnRow);

  m_configStatusView = new QPlainTextEdit(autoTab);
  m_configStatusView->setObjectName(QStringLiteral("makeAutotoolsConfigStatusView"));
  m_configStatusView->setAccessibleName(tr("Recorded config.status output"));
  m_configStatusView->setFrameShape(QFrame::StyledPanel);
  m_configStatusView->setReadOnly(true);
  m_configStatusView->setMaximumBlockCount(100);
  m_configStatusView->setMaximumHeight(80);
  m_configStatusView->setPlaceholderText(tr("config.status --config output appears here."));
  applyThemeStyle();
  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeModeChanged,
          this, [this](bool) { applyThemeStyle(); });
  connect(&core::ThemeManager::instance(), &core::ThemeManager::themeChanged,
          this, [this](const QString&) { applyThemeStyle(); });
  autoLayout->addWidget(m_configStatusView);
  m_tabs->addTab(autoTab, tr("Autotools"));
  rootLayout->addWidget(m_tabs);

  m_toolStatusLabel = new QLabel(this);
  m_toolStatusLabel->setObjectName(QStringLiteral("makeAutotoolsToolStatusLabel"));
  m_toolStatusLabel->setWordWrap(true);
  m_toolStatusLabel->setMinimumWidth(0);
  rootLayout->addWidget(m_toolStatusLabel);

  auto* dbRow = new QHBoxLayout();
  m_compileDbToolCombo = new QComboBox(this);
  m_compileDbToolCombo->setObjectName(QStringLiteral("makeAutotoolsCompileDbToolCombo"));
  m_compileDbToolCombo->setAccessibleName(tr("Compilation database generator tool"));
  m_compileDbToolCombo->addItem(tr("Auto (Bear / compiledb)"), QStringLiteral("auto"));
  m_compileDbToolCombo->addItem(tr("Bear"), QStringLiteral("bear"));
  m_compileDbToolCombo->addItem(tr("compiledb"), QStringLiteral("compiledb"));
  m_bearDryRunCheck = new QCheckBox(tr("Bear 4.2+ dry-run"), this);
  m_bearDryRunCheck->setObjectName(QStringLiteral("makeAutotoolsBearDryRunCheck"));
  m_bearDryRunCheck->setAccessibleName(tr("Use Bear 4.2+ parse-sh dry-run pipeline"));
  m_compileDbBtn = new QPushButton(tr("Generate compile_commands.json"), this);
  m_compileDbBtn->setObjectName(QStringLiteral("makeAutotoolsCompileDbBtn"));
  m_compileDbBtn->setAccessibleName(tr("Generate compile_commands.json for clangd"));
  dbRow->addWidget(m_compileDbToolCombo);
  dbRow->addWidget(m_bearDryRunCheck);
  dbRow->addStretch(1);
  dbRow->addWidget(m_compileDbBtn);
  rootLayout->addLayout(dbRow);

  connect(m_buildLayoutCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
          &MakeAutotoolsProviderSettingsWidget::onBuildLayoutChanged);
  connect(m_buildDirBrowseBtn, &QPushButton::clicked, this,
          &MakeAutotoolsProviderSettingsWidget::onBrowseBuildDir);
  connect(m_targetFilterEdit, &QLineEdit::textChanged, this,
          &MakeAutotoolsProviderSettingsWidget::applyTargetFilter);
  connect(m_targetsTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
    if (auto* locItem = m_targetsTable->item(row, 3)) {
      const QString file = locItem->data(Qt::UserRole).toString();
      const int line = locItem->data(Qt::UserRole + 1).toInt();
      if (!file.isEmpty() && line > 0) emit jumpToFileLineRequested(file, line);
    }
  });
  connect(m_introspectBtn, &QPushButton::clicked, this,
          &MakeAutotoolsProviderSettingsWidget::onIntrospectTargets);
  connect(m_probeBtn, &QPushButton::clicked, this,
          &MakeAutotoolsProviderSettingsWidget::onProbeUpToDate);
  connect(m_buildBtn, &QPushButton::clicked, this,
          &MakeAutotoolsProviderSettingsWidget::onBuildSelectedTarget);
  connect(m_autoreconfBtn, &QPushButton::clicked, this,
          &MakeAutotoolsProviderSettingsWidget::onRunAutoreconf);
  connect(m_helpBtn, &QPushButton::clicked, this,
          &MakeAutotoolsProviderSettingsWidget::onLoadConfigureHelp);
  connect(m_showConfigBtn, &QPushButton::clicked, this,
          &MakeAutotoolsProviderSettingsWidget::onShowConfigStatus);
  connect(m_recheckBtn, &QPushButton::clicked, this,
          &MakeAutotoolsProviderSettingsWidget::onRunConfigStatusRecheck);
  connect(m_configureBtn, &QPushButton::clicked, this,
          &MakeAutotoolsProviderSettingsWidget::onRunConfigure);
  connect(m_compileDbBtn, &QPushButton::clicked, this,
          &MakeAutotoolsProviderSettingsWidget::onGenerateCompileDb);
}

void MakeAutotoolsProviderSettingsWidget::applyWorkspaceSettingsToUi(
    const core::MakeAutotoolsWorkspaceSettings& s) {
  m_preferredGoal = s.activeGoal;
  m_buildDirEdit->setText(s.buildDirectory);
  m_makefileEdit->setText(s.makefile);
  m_jobsSpin->setValue(s.jobs);
  m_varsEdit->setText(s.extraMakeVars);
  m_traceCheck->setChecked(s.traceEnabled);
  m_dryRunCheck->setChecked(s.dryRunEnabled);
  m_configureArgsEdit->setText(s.configureArgs);
  m_configureEnvEdit->setText(formatEnvMap(s.configureEnv));
  m_forceCheck->setChecked(s.autoreconfForce);
  m_symlinkCheck->setChecked(s.autoreconfSymlink);
  m_bearDryRunCheck->setChecked(s.bearDryRun);
  const int toolIdx = m_compileDbToolCombo->findData(s.compileCommandsTool);
  if (toolIdx >= 0) m_compileDbToolCombo->setCurrentIndex(toolIdx);
}

void MakeAutotoolsProviderSettingsWidget::loadFromConfig(const core::LaunchConfiguration& cfg) {
  core::MakeAutotoolsWorkspaceSettings s = core::MakeAutotoolsDetector::loadWorkspaceSettings(m_workspaceRoot);
  const auto& o = cfg.providerOptions;
  if (o.contains(QStringLiteral("build_dir"))) s.buildDirectory = o.value(QStringLiteral("build_dir"));
  if (o.contains(QStringLiteral("makefile"))) s.makefile = o.value(QStringLiteral("makefile"));
  if (!cfg.buildTarget.trimmed().isEmpty()) s.activeGoal = cfg.buildTarget.trimmed();
  if (o.contains(QStringLiteral("jobs"))) {
    bool ok = false;
    const int j = o.value(QStringLiteral("jobs")).toInt(&ok);
    if (ok && j >= 0) s.jobs = j;
  }
  if (o.contains(QStringLiteral("extra_make_vars"))) s.extraMakeVars = o.value(QStringLiteral("extra_make_vars"));
  s.traceEnabled = parseBoolOpt(o, QStringLiteral("trace"), s.traceEnabled);
  s.dryRunEnabled = parseBoolOpt(o, QStringLiteral("dry_run"), s.dryRunEnabled);
  if (o.contains(QStringLiteral("configure_args"))) s.configureArgs = o.value(QStringLiteral("configure_args"));
  if (o.contains(QStringLiteral("configure_env"))) s.configureEnv = parseEnvOverrides(o.value(QStringLiteral("configure_env")));
  s.autoreconfForce = parseBoolOpt(o, QStringLiteral("autoreconf_force"), s.autoreconfForce);
  s.autoreconfSymlink = parseBoolOpt(o, QStringLiteral("autoreconf_symlink"), s.autoreconfSymlink);
  s.bearDryRun = parseBoolOpt(o, QStringLiteral("bear_dry_run"), s.bearDryRun);
  if (o.contains(QStringLiteral("compile_db_tool"))) s.compileCommandsTool = o.value(QStringLiteral("compile_db_tool"));

  applyWorkspaceSettingsToUi(s);
  refreshProjectState();
  if (cfg.providerId.trimmed().toLower() == QLatin1String("autotools") && m_tabs) {
    m_tabs->setCurrentIndex(1);
  }
}

void MakeAutotoolsProviderSettingsWidget::applyToConfig(core::LaunchConfiguration& cfg) const {
  const auto s = collectSettingsFromUi();
  auto setStr = [&](const QString& key, const QString& val) {
    if (!val.trimmed().isEmpty()) cfg.providerOptions.insert(key, val.trimmed());
    else cfg.providerOptions.remove(key);
  };
  auto setBool = [&](const QString& key, bool v) {
    cfg.providerOptions.insert(key, v ? QStringLiteral("true") : QStringLiteral("false"));
  };
  setStr(QStringLiteral("build_dir"), s.buildDirectory);
  setStr(QStringLiteral("makefile"), s.makefile);
  cfg.providerOptions.insert(QStringLiteral("jobs"), QString::number(s.jobs));
  setStr(QStringLiteral("extra_make_vars"), s.extraMakeVars);
  setBool(QStringLiteral("trace"), s.traceEnabled);
  setBool(QStringLiteral("dry_run"), s.dryRunEnabled);
  setStr(QStringLiteral("configure_args"), s.configureArgs);
  setStr(QStringLiteral("configure_env"), formatEnvMap(s.configureEnv));
  setBool(QStringLiteral("autoreconf_force"), s.autoreconfForce);
  setBool(QStringLiteral("autoreconf_symlink"), s.autoreconfSymlink);
  setBool(QStringLiteral("bear_dry_run"), s.bearDryRun);
  setStr(QStringLiteral("compile_db_tool"), s.compileCommandsTool);
  if (!s.activeGoal.trimmed().isEmpty()) cfg.buildTarget = s.activeGoal.trimmed();
  cfg.extraBuildArgs = s.extraMakeVars;
}

core::MakeAutotoolsWorkspaceSettings MakeAutotoolsProviderSettingsWidget::collectSettingsFromUi() const {
  core::MakeAutotoolsWorkspaceSettings s;
  s.buildDirectory = m_buildDirEdit->text().trimmed();
  s.makefile = m_makefileEdit->text().trimmed();
  if (const int row = m_targetsTable->currentRow(); row >= 0) {
    if (auto* item = m_targetsTable->item(row, 0)) s.activeGoal = item->text().trimmed();
  }
  s.jobs = m_jobsSpin->value();
  s.extraMakeVars = m_varsEdit->text().trimmed();
  s.traceEnabled = m_traceCheck->isChecked();
  s.dryRunEnabled = m_dryRunCheck->isChecked();
  s.configureArgs = m_configureArgsEdit->text().trimmed();
  s.configureEnv = parseEnvOverrides(m_configureEnvEdit->text());
  s.compileCommandsTool = m_compileDbToolCombo->currentData().toString();
  s.bearDryRun = m_bearDryRunCheck->isChecked();
  s.autoreconfForce = m_forceCheck->isChecked();
  s.autoreconfSymlink = m_symlinkCheck->isChecked();
  return s;
}

void MakeAutotoolsProviderSettingsWidget::saveWorkspaceSettings() {
  const QString root = !m_detection.projectRoot.isEmpty() ? m_detection.projectRoot : m_workspaceRoot;
  if (!root.isEmpty()) {
    (void)core::MakeAutotoolsDetector::saveWorkspaceSettings(root, collectSettingsFromUi());
  }
}

void MakeAutotoolsProviderSettingsWidget::setWorkspaceTrusted(bool) {
  updateTrustUiState();
}

void MakeAutotoolsProviderSettingsWidget::refreshProjectState() {
  const QString configuredBuild = m_buildDirEdit->text().trimmed();
  const QString probe = !m_targetPath.isEmpty() ? m_targetPath : m_workspaceRoot;
  m_detection = core::MakeAutotoolsDetector::detectProject(probe, m_workspaceRoot, configuredBuild);

  m_modeBadge->setText(tr("Mode: %1").arg(core::MakeAutotoolsDetector::projectKindLabel(m_detection.kind)));
  m_rootLabel->setText(!m_detection.projectRoot.isEmpty()
                           ? tr("Root: %1  |  Build: %2").arg(m_detection.projectRoot, m_detection.buildDirectory)
                           : tr("No Makefile or configure.ac detected in %1").arg(m_workspaceRoot));

  const QSignalBlocker layoutBlock(m_buildLayoutCombo);
  if (m_detection.isOutOfTree) {
    m_buildLayoutCombo->setCurrentIndex(0);
  } else if (!m_detection.projectRoot.isEmpty()) {
    m_buildLayoutCombo->setCurrentIndex(1);
  }
  if (m_buildDirEdit->text().trimmed().isEmpty() && !m_detection.buildDirectory.isEmpty()) {
    m_buildDirEdit->setText(m_detection.buildDirectory);
  }

  QStringList toolBits;
  toolBits << (m_tools.hasBear ? tr("bear: %1").arg(m_tools.bearVersion.isEmpty() ? tr("found") : m_tools.bearVersion)
                               : tr("bear: missing"));
  toolBits << (m_tools.hasCompiledb ? tr("compiledb: found") : tr("compiledb: missing"));
  toolBits << (m_tools.hasAutotoolsLsp ? tr("autotools-language-server: found")
                                       : tr("autotools-language-server: not installed"));
  m_toolStatusLabel->setText(toolBits.join(QStringLiteral("  |  ")));
  m_bearDryRunCheck->setEnabled(m_tools.hasBear && m_tools.bearSupportsParseSh);
  m_helpRecursiveCheck->setEnabled(m_detection.hasConfigSubdirs);

  const QString mf = !m_makefileEdit->text().trimmed().isEmpty() ? m_makefileEdit->text().trimmed()
                                                                  : m_detection.makefilePath;
  if (!mf.isEmpty() && QFileInfo::exists(mf)) {
    m_lastParse = core::MakeAutotoolsDetector::parseMakefileStatic(mf);
    populateTargetsTable(m_lastParse, m_preferredGoal);
  } else {
    m_lastParse = {};
    m_targetsTable->setRowCount(0);
  }

  updateTrustUiState();
}

void MakeAutotoolsProviderSettingsWidget::updateTrustUiState() {
  const bool trusted = isWorkspaceTrusted();
  const bool hasProject = (m_detection.kind != core::MakeAutotoolsProjectKind::None);
  const bool isAutotools = (m_detection.kind == core::MakeAutotoolsProjectKind::AutotoolsUnconfigured ||
                            m_detection.kind == core::MakeAutotoolsProjectKind::AutotoolsConfigured);
  const bool hasConfigStatus = !m_detection.configStatusPath.isEmpty() && QFileInfo::exists(m_detection.configStatusPath);

  m_introspectBtn->setEnabled(trusted && hasProject);
  m_probeBtn->setEnabled(trusted && hasProject);
  m_buildBtn->setEnabled(trusted && hasProject);
  m_autoreconfBtn->setEnabled(trusted && isAutotools);
  m_helpBtn->setEnabled(trusted && isAutotools);
  m_configureBtn->setEnabled(trusted && isAutotools);
  m_showConfigBtn->setEnabled(trusted && hasConfigStatus);
  m_recheckBtn->setEnabled(trusted && hasConfigStatus);
  m_compileDbBtn->setEnabled(trusted && hasProject);
}

void MakeAutotoolsProviderSettingsWidget::populateTargetsTable(const core::MakeParseResult& parsed,
                                                               const QString& preferredGoal) {
  m_targetsTable->setRowCount(0);
  const QString savedGoal = !preferredGoal.trimmed().isEmpty()
                                ? preferredGoal.trimmed()
                                : core::MakeAutotoolsDetector::loadWorkspaceSettings(m_workspaceRoot).activeGoal;
  int selectRow = -1;
  for (const auto& t : parsed.targets) {
    const int row = m_targetsTable->rowCount();
    m_targetsTable->insertRow(row);
    m_targetsTable->setItem(row, 0, new QTableWidgetItem(t.name));
    m_targetsTable->setItem(row, 1, new QTableWidgetItem(t.isPhony ? tr("Phony") : tr("File")));
    m_targetsTable->setItem(row, 2, new QTableWidgetItem(t.isStatic ? tr("Static") : tr("Introspected")));
    const QString locText =
        (!t.definingFile.isEmpty() && t.definingLine > 0)
            ? QStringLiteral("%1:%2").arg(QFileInfo(t.definingFile).fileName()).arg(t.definingLine)
            : QString();
    auto* locItem = new QTableWidgetItem(locText);
    locItem->setData(Qt::UserRole, t.definingFile);
    locItem->setData(Qt::UserRole + 1, t.definingLine);
    locItem->setToolTip(t.definingFile);
    m_targetsTable->setItem(row, 3, locItem);
    if (!savedGoal.isEmpty() && t.name == savedGoal) selectRow = row;
  }
  if (selectRow >= 0) m_targetsTable->selectRow(selectRow);
  applyTargetFilter();
}

void MakeAutotoolsProviderSettingsWidget::applyTargetFilter() {
  const QString needle = m_targetFilterEdit->text().trimmed();
  for (int r = 0; r < m_targetsTable->rowCount(); ++r) {
    auto* item = m_targetsTable->item(r, 0);
    const bool match = needle.isEmpty() || (item && item->text().contains(needle, Qt::CaseInsensitive));
    m_targetsTable->setRowHidden(r, !match);
  }
}

void MakeAutotoolsProviderSettingsWidget::populateOptionsTable(const core::AutotoolsConfigureHelp& help) {
  m_optionsTable->setRowCount(0);
  for (const auto& opt : help.options) {
    const int row = m_optionsTable->rowCount();
    m_optionsTable->insertRow(row);
    auto* flagItem = new QTableWidgetItem(opt.flag + opt.argHint);
    flagItem->setFlags(flagItem->flags() | Qt::ItemIsUserCheckable);
    flagItem->setCheckState(Qt::Unchecked);
    flagItem->setData(Qt::UserRole, opt.flag);
    flagItem->setData(Qt::UserRole + 1, static_cast<int>(opt.category));
    m_optionsTable->setItem(row, 0, flagItem);

    auto* catItem = new QTableWidgetItem(categoryLabel(opt.category));
    catItem->setFlags(catItem->flags() & ~Qt::ItemIsEditable);
    m_optionsTable->setItem(row, 1, catItem);

    auto* descItem = new QTableWidgetItem(opt.description);
    descItem->setFlags(descItem->flags() & ~Qt::ItemIsEditable);
    m_optionsTable->setItem(row, 2, descItem);

    m_optionsTable->setItem(row, 3, new QTableWidgetItem());
  }
}

QStringList MakeAutotoolsProviderSettingsWidget::collectSelectedOptionFlags() const {
  QStringList flags;
  for (int r = 0; r < m_optionsTable->rowCount(); ++r) {
    auto* flagItem = m_optionsTable->item(r, 0);
    if (!flagItem || flagItem->checkState() != Qt::Checked) continue;
    const QString flag = flagItem->data(Qt::UserRole).toString();
    const auto cat = static_cast<core::AutotoolsOptionCategory>(flagItem->data(Qt::UserRole + 1).toInt());
    const QString val = m_optionsTable->item(r, 3) ? m_optionsTable->item(r, 3)->text().trimmed() : QString();
    if (cat == core::AutotoolsOptionCategory::EnvVar) continue;
    if (!val.isEmpty()) flags.append(QStringLiteral("%1=%2").arg(flag, val));
    else flags.append(flag);
  }
  return flags;
}

void MakeAutotoolsProviderSettingsWidget::showStatusMessage(const QString& text, bool isError) {
  emit statusMessageChanged(text, isError);
}

void MakeAutotoolsProviderSettingsWidget::onBrowseBuildDir() {
  const QString startDir = !m_buildDirEdit->text().trimmed().isEmpty() ? m_buildDirEdit->text().trimmed()
                                                                       : m_detection.projectRoot;
  const QString chosen = FileDialogHelper::getExistingDirectory(this, tr("Select Build Directory"), startDir);
  if (!chosen.isEmpty()) {
    m_buildDirEdit->setText(chosen);
    refreshProjectState();
  }
}

void MakeAutotoolsProviderSettingsWidget::onBuildLayoutChanged(int idx) {
  const QString mode = m_buildLayoutCombo->itemData(idx).toString();
  if (m_detection.projectRoot.isEmpty()) return;
  if (mode == QLatin1String("vpath")) {
    m_buildDirEdit->setText(QDir(m_detection.projectRoot).filePath(QStringLiteral("build")));
  } else if (mode == QLatin1String("intree")) {
    m_buildDirEdit->setText(m_detection.projectRoot);
  }
}

void MakeAutotoolsProviderSettingsWidget::onIntrospectTargets() {
  saveWorkspaceSettings();
  const auto s = collectSettingsFromUi();
  const QString root = !m_detection.projectRoot.isEmpty() ? m_detection.projectRoot : m_workspaceRoot;
  const QString buildDir = !s.buildDirectory.isEmpty() ? s.buildDirectory : m_detection.buildDirectory;
  const auto res = core::MakeAutotoolsRunner::introspectMakeDatabase(
      root, buildDir, s.makefile, core::MakeAutotoolsDetector::splitCommandArgs(s.extraMakeVars));
  if (!res.ok) {
    showStatusMessage(res.errorMessage, true);
    return;
  }
  m_lastParse = res;
  populateTargetsTable(res, s.activeGoal);
  showStatusMessage(tr("Introspected %1 targets and %2 variables via make -rRp -n.")
                        .arg(res.targets.size())
                        .arg(res.variables.size()));
}

void MakeAutotoolsProviderSettingsWidget::onProbeUpToDate() {
  const auto s = collectSettingsFromUi();
  const QString root = !m_detection.projectRoot.isEmpty() ? m_detection.projectRoot : m_workspaceRoot;
  const QString buildDir = !s.buildDirectory.isEmpty() ? s.buildDirectory : m_detection.buildDirectory;
  QString err;
  const auto status = core::MakeAutotoolsRunner::probeTargetUpToDate(
      root, buildDir, s.activeGoal, s.makefile,
      core::MakeAutotoolsDetector::splitCommandArgs(s.extraMakeVars), 10000, &err);
  switch (status) {
    case core::MakeUpToDateStatus::UpToDate:
      showStatusMessage(tr("Target '%1' is up to date (make -q exit 0).").arg(s.activeGoal.isEmpty() ? tr("default") : s.activeGoal));
      break;
    case core::MakeUpToDateStatus::NeedsRebuild:
      showStatusMessage(tr("Target '%1' needs rebuild (make -q exit 1).").arg(s.activeGoal.isEmpty() ? tr("default") : s.activeGoal));
      break;
    case core::MakeUpToDateStatus::Untrusted:
    case core::MakeUpToDateStatus::Error:
    default:
      showStatusMessage(err.isEmpty() ? tr("make -q failed.") : err, true);
      break;
  }
}

void MakeAutotoolsProviderSettingsWidget::onBuildSelectedTarget() {
  QString trustErr;
  const QString root = !m_detection.projectRoot.isEmpty() ? m_detection.projectRoot : m_workspaceRoot;
  if (!core::MakeAutotoolsRunner::checkWorkspaceTrust(root, &trustErr)) {
    showStatusMessage(trustErr, true);
    return;
  }
  saveWorkspaceSettings();
  const auto s = collectSettingsFromUi();
  const auto spec = core::MakeAutotoolsRunner::buildMakeCommand(m_detection, s);
  emit runBuildCommandRequested(spec, tr("BUILDING [Make]"), QString());
  showStatusMessage(tr("Started: %1").arg(spec.shellCommand));
}

void MakeAutotoolsProviderSettingsWidget::onRunAutoreconf() {
  saveWorkspaceSettings();
  const QString root = !m_detection.projectRoot.isEmpty() ? m_detection.projectRoot : m_workspaceRoot;
  QString err;
  const auto spec = core::MakeAutotoolsRunner::buildAutoreconfCommand(
      root, m_detection, m_forceCheck->isChecked(), m_symlinkCheck->isChecked(), &err);
  if (spec.program.isEmpty()) {
    showStatusMessage(err, true);
    return;
  }
  emit runBuildCommandRequested(spec, tr("AUTORECONF"), QString());
  showStatusMessage(tr("Started: %1").arg(spec.shellCommand));
}

void MakeAutotoolsProviderSettingsWidget::onLoadConfigureHelp() {
  const QString root = !m_detection.projectRoot.isEmpty() ? m_detection.projectRoot : m_workspaceRoot;
  const QString cfgPath = !m_detection.configureScriptPath.isEmpty()
                              ? m_detection.configureScriptPath
                              : QDir(root).filePath(QStringLiteral("configure"));
  const auto help = core::MakeAutotoolsRunner::queryConfigureHelp(
      root, cfgPath, m_helpRecursiveCheck->isChecked());
  if (!help.ok) {
    showStatusMessage(help.errorMessage, true);
    return;
  }
  populateOptionsTable(help);
  showStatusMessage(tr("Loaded %1 configure options.").arg(help.options.size()));
}

void MakeAutotoolsProviderSettingsWidget::onShowConfigStatus() {
  const QString root = !m_detection.projectRoot.isEmpty() ? m_detection.projectRoot : m_workspaceRoot;
  QString raw;
  QStringList parsed;
  QString err;
  if (!core::MakeAutotoolsRunner::queryConfigStatusConfig(
          root, m_detection.configStatusPath, &raw, &parsed, &err)) {
    showStatusMessage(err, true);
    return;
  }
  m_configStatusView->setPlainText(raw.isEmpty() ? tr("(configured with default options)") : raw);
  showStatusMessage(tr("Loaded %1 recorded configure option(s).").arg(parsed.size()));
}

void MakeAutotoolsProviderSettingsWidget::onRunConfigStatusRecheck() {
  const QString root = !m_detection.projectRoot.isEmpty() ? m_detection.projectRoot : m_workspaceRoot;
  QString err;
  const auto spec = core::MakeAutotoolsRunner::buildConfigStatusRecheckCommand(root, m_detection, &err);
  if (spec.program.isEmpty()) {
    showStatusMessage(err, true);
    return;
  }
  emit runBuildCommandRequested(spec, tr("CONFIG.STATUS --RECHECK"), QString());
  showStatusMessage(tr("Started: %1").arg(spec.shellCommand));
}

void MakeAutotoolsProviderSettingsWidget::onRunConfigure() {
  saveWorkspaceSettings();
  const auto s = collectSettingsFromUi();
  const QString root = !m_detection.projectRoot.isEmpty() ? m_detection.projectRoot : m_workspaceRoot;
  QString err;
  const auto spec = core::MakeAutotoolsRunner::buildConfigureCommand(
      root, m_detection, s, collectSelectedOptionFlags(), &err);
  if (spec.program.isEmpty()) {
    showStatusMessage(err, true);
    return;
  }
  emit runBuildCommandRequested(spec, tr("CONFIGURING [Autotools]"), QString());
  showStatusMessage(tr("Started: %1").arg(spec.shellCommand));
}

void MakeAutotoolsProviderSettingsWidget::onGenerateCompileDb() {
  saveWorkspaceSettings();
  const auto s = collectSettingsFromUi();
  const QString root = !m_detection.projectRoot.isEmpty() ? m_detection.projectRoot : m_workspaceRoot;
  QString outDbPath;
  QString err;
  const auto spec = core::MakeAutotoolsRunner::buildCompileDbCommand(
      root, m_detection, s, m_tools, &outDbPath, &err);
  if (spec.program.isEmpty()) {
    showStatusMessage(err, true);
    return;
  }
  const QString outDir = QFileInfo(outDbPath).absolutePath();
  emit runBuildCommandRequested(spec, tr("GENERATING compile_commands.json"), outDir);
  showStatusMessage(tr("Generating %1...").arg(outDbPath));
}

}  // namespace gridlock::ui
