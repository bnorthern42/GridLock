/**
 * @file GitSetupConfigDialog.cpp
 * @brief Implementation of GitSetupConfigDialog for Git Init, Clone, Config, Aliases, Credentials, and Diagnostics.
 */

#include "GitSetupConfigDialog.hpp"
#include "core/git/GitGutterWorker.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../utils/FileDialogHelper.hpp"
#include "../../widgets/EmptyStateItemView.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <algorithm>

namespace gridlock::ui {

GitSetupConfigDialog::GitSetupConfigDialog(const QString& repoRoot,
                                           int initialPage,
                                           QWidget* parent)
    : QDialog(parent), m_repoRoot(repoRoot.trimmed()) {
  setObjectName(QStringLiteral("GitSetupConfigDialog"));
  setWindowTitle(tr("Git Setup, Config & Diagnostics"));
  if (QScreen* scr = screen()) {
    const QRect avail = scr->availableGeometry();
    resize((std::min)(780, avail.width() * 4 / 5), (std::min)(560, avail.height() * 4 / 5));
  } else {
    resize(780, 560);
  }

  m_service = new core::git::GitSetupConfigService(this);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(10, 10, 10, 10);
  root->setSpacing(8);

  m_tabs = new QTabWidget(this);
  m_tabs->setObjectName(QStringLiteral("gitSetupConfigTabs"));
  auto* initClonePage = new QWidget(m_tabs);
  auto* configAliasesPage = new QWidget(m_tabs);
  auto* credDiagPage = new QWidget(m_tabs);

  buildInitClonePage(initClonePage);
  buildConfigAliasesPage(configAliasesPage);
  buildCredentialsDiagPage(credDiagPage);

  m_tabs->addTab(initClonePage, tr("Init && Clone"));
  m_tabs->addTab(configAliasesPage, tr("Config && Aliases"));
  m_tabs->addTab(credDiagPage, tr("Credentials && Diagnostics"));
  root->addWidget(m_tabs, 1);

  m_statusLabel = new QLabel(tr("Ready"), this);
  m_statusLabel->setObjectName(QStringLiteral("gitSetupStatusLabel"));
  m_statusLabel->setWordWrap(true);
  root->addWidget(m_statusLabel);

  auto* btnBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
  connect(btnBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
  root->addWidget(btnBox);

  // Wire async service signals
  connect(m_service, &core::git::GitSetupConfigService::cloneProgress, this,
          [this](quint64, const QString& line) {
            if (m_progressLog) m_progressLog->appendPlainText(line);
          });

  connect(m_service, &core::git::GitSetupConfigService::configListed, this,
          [this](quint64, const QVector<core::git::GitConfigEntry>& entries,
                 const core::git::GitSetupOpResult& res) {
            if (!m_configTable) return;
            m_configTable->setRowCount(0);
            if (!res.ok) {
              m_statusLabel->setText(res.errorMessage);
              return;
            }
            m_configTable->setRowCount(entries.size());
            for (int r = 0; r < entries.size(); ++r) {
              m_configTable->setItem(r, 0, new QTableWidgetItem(entries[r].origin));
              m_configTable->setItem(r, 1, new QTableWidgetItem(entries[r].key));
              m_configTable->setItem(r, 2, new QTableWidgetItem(entries[r].value));
            }
            m_configTable->resizeColumnToContents(1);
          });

  connect(m_service, &core::git::GitSetupConfigService::aliasesListed, this,
          [this](quint64, const QVector<core::git::GitAliasEntry>& aliases,
                 const core::git::GitSetupOpResult& res) {
            if (!m_aliasTable) return;
            m_aliasTable->setRowCount(0);
            if (!res.ok) return;
            m_aliasTable->setRowCount(aliases.size());
            for (int r = 0; r < aliases.size(); ++r) {
              m_aliasTable->setItem(r, 0, new QTableWidgetItem(aliases[r].name));
              m_aliasTable->setItem(r, 1, new QTableWidgetItem(aliases[r].command));
              m_aliasTable->setItem(r, 2, new QTableWidgetItem(aliases[r].origin));
            }
            m_aliasTable->resizeColumnToContents(0);
          });

  connect(m_service, &core::git::GitSetupConfigService::credentialHelpersListed, this,
          [this](quint64, const QVector<core::git::GitCredentialHelperEntry>& helpers,
                 const core::git::GitSetupOpResult& res) {
            if (!m_credTable) return;
            m_credTable->setRowCount(0);
            if (!res.ok) return;
            m_credTable->setRowCount(helpers.size());
            for (int r = 0; r < helpers.size(); ++r) {
              m_credTable->setItem(r, 0, new QTableWidgetItem(helpers[r].origin));
              m_credTable->setItem(r, 1, new QTableWidgetItem(helpers[r].key));
              m_credTable->setItem(r, 2, new QTableWidgetItem(helpers[r].helper));
            }
            m_credTable->resizeColumnToContents(1);
          });

  connect(m_service, &core::git::GitSetupConfigService::helpTextReady, this,
          [this](quint64, const QString& topic, const QString& text,
                 const core::git::GitSetupOpResult& res) {
            if (!m_diagOutput) return;
            m_diagOutput->setPlainText(res.ok ? text : res.errorMessage);
            m_statusLabel->setText(res.ok ? tr("Loaded Git help for '%1'.").arg(topic)
                                          : res.errorMessage);
          });

  connect(m_service, &core::git::GitSetupConfigService::operationFinished, this,
          [this](quint64, const QString& op, const core::git::GitSetupOpResult& res) {
            if (op == QLatin1String("config-list") || op == QLatin1String("alias-list") ||
                op == QLatin1String("credential-list") || op == QLatin1String("help") ||
                op == QLatin1String("help-fallback")) {
              return;
            }
            const QString msg = res.ok
                                    ? (res.artifactPath.isEmpty()
                                           ? tr("git %1 completed.").arg(op)
                                           : tr("git %1 completed: %2").arg(op, res.artifactPath))
                                    : res.errorMessage;
            m_statusLabel->setText(msg);
            if (op == QLatin1String("init") || op == QLatin1String("clone")) {
              if (m_progressLog) m_progressLog->appendPlainText(msg);
              if (res.ok && !res.artifactPath.isEmpty()) {
                m_repoRoot = res.artifactPath;
                updateInitButtonState();
                emit repositoryReady(res.artifactPath);
              }
            } else if (op == QLatin1String("config-set") || op == QLatin1String("config-unset") ||
                       op == QLatin1String("alias-set") || op == QLatin1String("alias-unset")) {
              if (res.ok) refreshConfigAndAliases();
            } else if (op == QLatin1String("bugreport")) {
              if (m_diagOutput) {
                m_diagOutput->setPlainText(res.ok ? msg : res.errorMessage);
              }
            }
          });

  connect(m_tabs, &QTabWidget::currentChanged, this, [this](int idx) {
    if (idx == 1) refreshConfigAndAliases();
    else if (idx == 2) refreshCredentials();
  });

  reloadStyle();
  auto& tm = core::ThemeManager::instance();
  connect(&tm, &core::ThemeManager::themeChanged, this, [this](const QString&) { reloadStyle(); });
  connect(&tm, &core::ThemeManager::themeModeChanged, this, [this](bool) { reloadStyle(); });
  selectPage(initialPage);
}

void GitSetupConfigDialog::buildInitClonePage(QWidget* page) {
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(6, 6, 6, 6);
  lay->setSpacing(8);

  // Init Repository box
  auto* initBox = new QGroupBox(tr("Initialize New Repository (git init)"), page);
  auto* initForm = new QFormLayout(initBox);
  auto* initPathRow = new QHBoxLayout();
  m_initPathEdit = new QLineEdit(m_repoRoot, initBox);
  m_initPathEdit->setObjectName(QStringLiteral("gitInitPathEdit"));
  m_initPathEdit->setAccessibleName(tr("Directory path for new Git repository"));
  m_initPathEdit->setPlaceholderText(tr("Directory path for new repository"));
  auto* initBrowseBtn = new QPushButton(tr("Browse..."), initBox);
  initBrowseBtn->setAccessibleName(tr("Browse directory for git init"));
  connect(initBrowseBtn, &QPushButton::clicked, this, [this]() {
    const QString d = FileDialogHelper::getExistingDirectory(
        this, tr("Select Directory to Initialize"), m_initPathEdit->text().isEmpty() ? m_repoRoot : m_initPathEdit->text());
    if (!d.isEmpty()) m_initPathEdit->setText(d);
  });
  initPathRow->addWidget(m_initPathEdit, 1);
  initPathRow->addWidget(initBrowseBtn);
  initForm->addRow(tr("Directory:"), initPathRow);

  auto* initOptsRow = new QHBoxLayout();
  m_initBranchEdit = new QLineEdit(QStringLiteral("main"), initBox);
  m_initBranchEdit->setObjectName(QStringLiteral("gitInitBranchEdit"));
  m_initBranchEdit->setAccessibleName(tr("Initial branch name for git init"));
  m_initBranchEdit->setPlaceholderText(tr("Initial branch (e.g. main)"));
  m_initBareCheck = new QCheckBox(tr("Bare repository (--bare)"), initBox);
  m_initBareCheck->setObjectName(QStringLiteral("gitInitBareCheck"));
  m_initRunBtn = new QPushButton(tr("Initialize"), initBox);
  m_initRunBtn->setObjectName(QStringLiteral("gitInitRunBtn"));
  m_initRunBtn->setAccessibleName(tr("Run git init"));
  connect(m_initRunBtn, &QPushButton::clicked, this, [this]() {
    m_service->initRepo(m_initPathEdit->text().trimmed(), m_initBareCheck->isChecked(),
                        m_initBranchEdit->text().trimmed());
  });
  connect(m_initPathEdit, &QLineEdit::textChanged, this, [this](const QString&) {
    updateInitButtonState();
  });
  initOptsRow->addWidget(m_initBranchEdit, 1);
  initOptsRow->addWidget(m_initBareCheck);
  initOptsRow->addWidget(m_initRunBtn);
  initForm->addRow(tr("Initial Branch:"), initOptsRow);
  lay->addWidget(initBox);
  updateInitButtonState();

  // Clone Repository box
  auto* cloneBox = new QGroupBox(tr("Clone Repository (git clone)"), page);
  auto* cloneForm = new QFormLayout(cloneBox);
  m_cloneUrlEdit = new QLineEdit(cloneBox);
  m_cloneUrlEdit->setObjectName(QStringLiteral("gitCloneUrlEdit"));
  m_cloneUrlEdit->setAccessibleName(tr("Source repository URL for git clone"));
  m_cloneUrlEdit->setPlaceholderText(tr("https://..., git@..., or local repository path"));
  cloneForm->addRow(tr("Source URL:"), m_cloneUrlEdit);

  auto* cloneDestRow = new QHBoxLayout();
  m_cloneDestEdit = new QLineEdit(cloneBox);
  m_cloneDestEdit->setObjectName(QStringLiteral("gitCloneDestEdit"));
  m_cloneDestEdit->setAccessibleName(tr("Destination directory for git clone"));
  m_cloneDestEdit->setPlaceholderText(tr("Destination directory path"));
  auto* cloneBrowseBtn = new QPushButton(tr("Browse..."), cloneBox);
  cloneBrowseBtn->setAccessibleName(tr("Browse destination directory for git clone"));
  connect(cloneBrowseBtn, &QPushButton::clicked, this, [this]() {
    const QString d = FileDialogHelper::getExistingDirectory(
        this, tr("Select Destination Directory"), m_repoRoot.isEmpty() ? QDir::homePath() : m_repoRoot);
    if (!d.isEmpty()) m_cloneDestEdit->setText(d);
  });
  cloneDestRow->addWidget(m_cloneDestEdit, 1);
  cloneDestRow->addWidget(cloneBrowseBtn);
  cloneForm->addRow(tr("Destination:"), cloneDestRow);

  auto* cloneOptsRow = new QHBoxLayout();
  m_cloneBranchEdit = new QLineEdit(cloneBox);
  m_cloneBranchEdit->setObjectName(QStringLiteral("gitCloneBranchEdit"));
  m_cloneBranchEdit->setAccessibleName(tr("Optional branch to check out when cloning"));
  m_cloneBranchEdit->setPlaceholderText(tr("Optional branch"));
  m_cloneDepthSpin = new QSpinBox(cloneBox);
  m_cloneDepthSpin->setObjectName(QStringLiteral("gitCloneDepthSpin"));
  m_cloneDepthSpin->setAccessibleName(tr("Shallow clone history depth"));
  m_cloneDepthSpin->setRange(0, 100000);
  m_cloneDepthSpin->setSpecialValueText(tr("Full"));
  m_cloneDepthSpin->setPrefix(tr("Depth: "));
  m_cloneRecursiveCheck = new QCheckBox(tr("Submodules"), cloneBox);
  m_cloneRecursiveCheck->setObjectName(QStringLiteral("gitCloneRecursiveCheck"));
  auto* cloneRunBtn = new QPushButton(tr("Clone"), cloneBox);
  cloneRunBtn->setObjectName(QStringLiteral("gitCloneRunBtn"));
  cloneRunBtn->setAccessibleName(tr("Run git clone"));
  connect(cloneRunBtn, &QPushButton::clicked, this, [this]() {
    triggerCloneWithValidation();
  });
  cloneOptsRow->addWidget(m_cloneBranchEdit, 1);
  cloneOptsRow->addWidget(m_cloneDepthSpin);
  cloneOptsRow->addWidget(m_cloneRecursiveCheck);
  cloneOptsRow->addWidget(cloneRunBtn);
  cloneForm->addRow(tr("Options:"), cloneOptsRow);
  lay->addWidget(cloneBox);

  m_progressLog = new QPlainTextEdit(page);
  m_progressLog->setObjectName(QStringLiteral("gitCloneProgressLog"));
  m_progressLog->setReadOnly(true);
  m_progressLog->setPlaceholderText(tr("Init and clone progress output appears here..."));
  m_progressLog->setAccessibleName(tr("Git init and clone progress log"));
  lay->addWidget(m_progressLog, 1);
}

void GitSetupConfigDialog::buildConfigAliasesPage(QWidget* page) {
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(6, 6, 6, 6);
  lay->setSpacing(6);

  auto* topRow = new QHBoxLayout();
  topRow->addWidget(new QLabel(tr("Scope:"), page));
  m_scopeCombo = new QComboBox(page);
  m_scopeCombo->setObjectName(QStringLiteral("gitConfigScopeCombo"));
  m_scopeCombo->setAccessibleName(tr("Git configuration scope"));
  m_scopeCombo->addItem(tr("Local"), static_cast<int>(core::git::GitConfigScope::Local));
  m_scopeCombo->addItem(tr("Global"), static_cast<int>(core::git::GitConfigScope::Global));
  m_scopeCombo->addItem(tr("System"), static_cast<int>(core::git::GitConfigScope::System));
  m_scopeCombo->addItem(tr("All"), static_cast<int>(core::git::GitConfigScope::All));
  m_scopeCombo->setCurrentIndex(m_repoRoot.isEmpty() ? 1 : 0);
  connect(m_scopeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) { refreshConfigAndAliases(); });
  auto* refreshBtn = new QPushButton(tr("Refresh"), page);
  refreshBtn->setAccessibleName(tr("Refresh Git configuration and aliases"));
  connect(refreshBtn, &QPushButton::clicked, this, &GitSetupConfigDialog::refreshConfigAndAliases);
  topRow->addWidget(m_scopeCombo);
  topRow->addStretch(1);
  topRow->addWidget(refreshBtn);
  lay->addLayout(topRow);

  auto* split = new QSplitter(Qt::Vertical, page);
  split->setChildrenCollapsible(false);

  // Config pane
  auto* cfgPane = new QWidget(split);
  auto* cfgLay = new QVBoxLayout(cfgPane);
  cfgLay->setContentsMargins(0, 0, 0, 0);
  cfgLay->setSpacing(4);
  m_configTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No Git config entries in this scope."); }, 0, 3, cfgPane);
  m_configTable->setObjectName(QStringLiteral("gitConfigTable"));
  m_configTable->setHorizontalHeaderLabels({tr("Origin"), tr("Key"), tr("Value")});
  m_configTable->verticalHeader()->setVisible(false);
  m_configTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_configTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_configTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_configTable->horizontalHeader()->setStretchLastSection(true);
  connect(m_configTable, &QTableWidget::cellClicked, this, [this](int row, int) {
    if (auto* k = m_configTable->item(row, 1)) m_cfgKeyEdit->setText(k->text());
    if (auto* v = m_configTable->item(row, 2)) m_cfgValEdit->setText(v->text());
  });
  cfgLay->addWidget(m_configTable, 1);

  auto* cfgEditRow = new QHBoxLayout();
  m_cfgKeyEdit = new QLineEdit(cfgPane);
  m_cfgKeyEdit->setObjectName(QStringLiteral("gitConfigKeyEdit"));
  m_cfgKeyEdit->setAccessibleName(tr("Git configuration key name"));
  m_cfgKeyEdit->setPlaceholderText(tr("section.key (e.g. user.name)"));
  m_cfgValEdit = new QLineEdit(cfgPane);
  m_cfgValEdit->setObjectName(QStringLiteral("gitConfigValEdit"));
  m_cfgValEdit->setAccessibleName(tr("Git configuration key value"));
  m_cfgValEdit->setPlaceholderText(tr("value"));
  auto* setBtn = new QPushButton(tr("Set"), cfgPane);
  setBtn->setAccessibleName(tr("Set Git configuration key"));
  connect(setBtn, &QPushButton::clicked, this, [this]() {
    auto scope = selectedScope();
    if (scope == core::git::GitConfigScope::All) scope = core::git::GitConfigScope::Local;
    m_service->setConfig(m_repoRoot, m_cfgKeyEdit->text().trimmed(), m_cfgValEdit->text(), scope);
  });
  auto* unsetBtn = new QPushButton(tr("Unset"), cfgPane);
  unsetBtn->setAccessibleName(tr("Unset Git configuration key"));
  connect(unsetBtn, &QPushButton::clicked, this, [this]() {
    auto scope = selectedScope();
    if (scope == core::git::GitConfigScope::All) scope = core::git::GitConfigScope::Local;
    m_service->unsetConfig(m_repoRoot, m_cfgKeyEdit->text().trimmed(), scope);
  });
  cfgEditRow->addWidget(m_cfgKeyEdit, 1);
  cfgEditRow->addWidget(m_cfgValEdit, 1);
  cfgEditRow->addWidget(setBtn);
  cfgEditRow->addWidget(unsetBtn);
  cfgLay->addLayout(cfgEditRow);

  // Aliases pane
  auto* aliasPane = new QWidget(split);
  auto* aliasLay = new QVBoxLayout(aliasPane);
  aliasLay->setContentsMargins(0, 0, 0, 0);
  aliasLay->setSpacing(4);
  aliasLay->addWidget(new QLabel(tr("Aliases"), aliasPane));
  m_aliasTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No Git aliases configured."); }, 0, 3, aliasPane);
  m_aliasTable->setObjectName(QStringLiteral("gitAliasTable"));
  m_aliasTable->setHorizontalHeaderLabels({tr("Alias"), tr("Command"), tr("Origin")});
  m_aliasTable->verticalHeader()->setVisible(false);
  m_aliasTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_aliasTable->setSelectionMode(QAbstractItemView::SingleSelection);
  m_aliasTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_aliasTable->horizontalHeader()->setStretchLastSection(true);
  connect(m_aliasTable, &QTableWidget::cellClicked, this, [this](int row, int) {
    if (auto* n = m_aliasTable->item(row, 0)) m_aliasNameEdit->setText(n->text());
    if (auto* c = m_aliasTable->item(row, 1)) m_aliasCmdEdit->setText(c->text());
  });
  aliasLay->addWidget(m_aliasTable, 1);

  auto* aliasRow = new QHBoxLayout();
  m_aliasNameEdit = new QLineEdit(aliasPane);
  m_aliasNameEdit->setObjectName(QStringLiteral("gitAliasNameEdit"));
  m_aliasNameEdit->setAccessibleName(tr("Git alias name"));
  m_aliasNameEdit->setPlaceholderText(tr("alias name (e.g. st)"));
  m_aliasCmdEdit = new QLineEdit(aliasPane);
  m_aliasCmdEdit->setObjectName(QStringLiteral("gitAliasCmdEdit"));
  m_aliasCmdEdit->setAccessibleName(tr("Git alias command expansion"));
  m_aliasCmdEdit->setPlaceholderText(tr("git command (e.g. status -sb)"));
  auto* addAliasBtn = new QPushButton(tr("Set Alias"), aliasPane);
  addAliasBtn->setAccessibleName(tr("Set Git alias"));
  connect(addAliasBtn, &QPushButton::clicked, this, [this]() {
    auto scope = selectedScope();
    if (scope == core::git::GitConfigScope::All) scope = core::git::GitConfigScope::Local;
    m_service->setAlias(m_repoRoot, m_aliasNameEdit->text().trimmed(), m_aliasCmdEdit->text().trimmed(), scope);
  });
  auto* rmAliasBtn = new QPushButton(tr("Remove"), aliasPane);
  rmAliasBtn->setAccessibleName(tr("Remove Git alias"));
  connect(rmAliasBtn, &QPushButton::clicked, this, [this]() {
    auto scope = selectedScope();
    if (scope == core::git::GitConfigScope::All) scope = core::git::GitConfigScope::Local;
    m_service->unsetAlias(m_repoRoot, m_aliasNameEdit->text().trimmed(), scope);
  });
  aliasRow->addWidget(m_aliasNameEdit, 1);
  aliasRow->addWidget(m_aliasCmdEdit, 2);
  aliasRow->addWidget(addAliasBtn);
  aliasRow->addWidget(rmAliasBtn);
  aliasLay->addLayout(aliasRow);

  split->addWidget(cfgPane);
  split->addWidget(aliasPane);
  split->setStretchFactor(0, 60);
  split->setStretchFactor(1, 40);
  lay->addWidget(split, 1);
}

void GitSetupConfigDialog::buildCredentialsDiagPage(QWidget* page) {
  auto* lay = new QVBoxLayout(page);
  lay->setContentsMargins(6, 6, 6, 6);
  lay->setSpacing(6);

  lay->addWidget(new QLabel(tr("Configured Credential Helpers"), page));
  m_credTable = new EmptyStateItemView<QTableWidget>(
      []() { return QObject::tr("No credential.helper entries configured."); }, 0, 3, page);
  m_credTable->setObjectName(QStringLiteral("gitCredentialTable"));
  m_credTable->setHorizontalHeaderLabels({tr("Origin"), tr("Key"), tr("Helper")});
  m_credTable->verticalHeader()->setVisible(false);
  m_credTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_credTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_credTable->horizontalHeader()->setStretchLastSection(true);
  lay->addWidget(m_credTable, 1);

  auto* diagRow = new QHBoxLayout();
  m_diagnoseCheck = new QCheckBox(tr("Include git diagnose bundle"), page);
  m_diagnoseCheck->setObjectName(QStringLiteral("gitIncludeDiagnoseCheck"));
  auto* bugReportBtn = new QPushButton(tr("Export Bug Report..."), page);
  bugReportBtn->setObjectName(QStringLiteral("gitBugReportBtn"));
  bugReportBtn->setAccessibleName(tr("Generate Git bugreport file"));
  connect(bugReportBtn, &QPushButton::clicked, this, [this]() {
    const QString outDir = FileDialogHelper::getExistingDirectory(
        this, tr("Select Output Directory for Git Bug Report"),
        m_repoRoot.isEmpty() ? QDir::homePath() : m_repoRoot);
    if (outDir.isEmpty()) return;
    m_service->generateBugReport(m_repoRoot, outDir, m_diagnoseCheck->isChecked());
  });
  diagRow->addWidget(m_diagnoseCheck);
  diagRow->addWidget(bugReportBtn);
  diagRow->addStretch(1);

  m_helpTopicCombo = new QComboBox(page);
  m_helpTopicCombo->setObjectName(QStringLiteral("gitHelpTopicCombo"));
  m_helpTopicCombo->setAccessibleName(tr("Git help topic selector"));
  m_helpTopicCombo->setEditable(true);
  m_helpTopicCombo->addItems({QStringLiteral("config"), QStringLiteral("init"), QStringLiteral("clone"),
                              QStringLiteral("bisect"), QStringLiteral("worktree"), QStringLiteral("notes"),
                              QStringLiteral("stash"), QStringLiteral("reflog")});
  auto* helpBtn = new QPushButton(tr("Show Git Help"), page);
  helpBtn->setObjectName(QStringLiteral("gitShowHelpBtn"));
  helpBtn->setAccessibleName(tr("Display Git help text for topic"));
  connect(helpBtn, &QPushButton::clicked, this, [this]() {
    m_service->showHelp(m_helpTopicCombo->currentText().trimmed());
  });
  diagRow->addWidget(m_helpTopicCombo);
  diagRow->addWidget(helpBtn);
  lay->addLayout(diagRow);

  m_diagOutput = new QPlainTextEdit(page);
  m_diagOutput->setObjectName(QStringLiteral("gitDiagHelpOutput"));
  m_diagOutput->setReadOnly(true);
  m_diagOutput->setPlaceholderText(tr("Git help and bugreport output appears here..."));
  m_diagOutput->setAccessibleName(tr("Git help and diagnostic output"));
  lay->addWidget(m_diagOutput, 2);
}

void GitSetupConfigDialog::setRepositoryRoot(const QString& repoRoot) {
  m_repoRoot = repoRoot.trimmed();
  if (m_initPathEdit && m_initPathEdit->text().trimmed().isEmpty()) {
    m_initPathEdit->setText(m_repoRoot);
  }
  updateInitButtonState();
}

core::git::CloneDestinationCheck GitSetupConfigDialog::validateCloneDestination(
    const QString& destPath, const QString& repoUrl) {
  return core::git::GitRepoLocator::checkCloneDestination(destPath, repoUrl);
}

void GitSetupConfigDialog::triggerCloneWithValidation() {
  const QString url = m_cloneUrlEdit ? m_cloneUrlEdit->text().trimmed() : QString();
  const QString dest = m_cloneDestEdit ? m_cloneDestEdit->text().trimmed() : QString();
  if (!dest.isEmpty()) {
    const auto check = validateCloneDestination(dest, url);
    if (check.hasConflict) {
      QMessageBox box(this);
      box.setObjectName(QStringLiteral("gitCloneDestinationWarningBox"));
      box.setIcon(QMessageBox::Warning);
      box.setWindowTitle(tr("Clone Destination Conflict"));
      box.setText(check.reason);
      box.setInformativeText(
          tr("Choose an empty folder outside any existing Git repository to avoid nested "
             "repositories or overwriting existing files."));
      QPushButton* chooseBtn =
          box.addButton(tr("Choose Different Directory..."), QMessageBox::AcceptRole);
      box.addButton(QMessageBox::Cancel);
      box.setDefaultButton(chooseBtn);
      const auto pal = core::ThemeManager::activePalette();
      box.setStyleSheet(QStringLiteral(
          "QMessageBox#gitCloneDestinationWarningBox { background-color: %1; color: %2; }"
          "QMessageBox#gitCloneDestinationWarningBox QLabel { color: %2; }")
                            .arg(pal.canvasHex, pal.textHex));
      box.exec();
      if (box.clickedButton() == chooseBtn) {
        const QString startDir = !check.existingRepoRoot.isEmpty()
                                     ? QFileInfo(check.existingRepoRoot).absolutePath()
                                     : QDir::homePath();
        const QString picked = FileDialogHelper::getExistingDirectory(
            this, tr("Choose Different Clone Destination"), startDir);
        if (!picked.isEmpty() && m_cloneDestEdit) {
          m_cloneDestEdit->setText(picked);
        }
        if (m_cloneDestEdit) {
          m_cloneDestEdit->setFocus();
          m_cloneDestEdit->selectAll();
        }
      }
      return;
    }
  }
  if (m_progressLog) m_progressLog->clear();
  m_service->cloneRepo(url, dest, m_cloneBranchEdit ? m_cloneBranchEdit->text().trimmed() : QString(),
                       m_cloneDepthSpin ? m_cloneDepthSpin->value() : 0,
                       m_cloneRecursiveCheck ? m_cloneRecursiveCheck->isChecked() : false);
}

void GitSetupConfigDialog::updateInitButtonState() {
  if (!m_initRunBtn) return;
  const QString candidate = m_initPathEdit ? m_initPathEdit->text().trimmed() : m_repoRoot;
  const bool hasDir = !candidate.isEmpty() && QFileInfo(candidate).isDir();
  const auto repoInfo = hasDir ? core::git::GitRepoLocator::locate(candidate)
                               : core::git::GitRepoInfo{};
  const bool alreadyRepo = repoInfo.valid;
  m_initRunBtn->setEnabled(hasDir && !alreadyRepo);
  m_initRunBtn->setToolTip(
      alreadyRepo ? tr("A Git repository already exists at %1.").arg(repoInfo.workTreeRoot)
                  : (!hasDir ? tr("Select an existing folder to initialize a Git repository.")
                             : tr("Initialize a new Git repository in the selected folder.")));
}

void GitSetupConfigDialog::selectPage(int index) {
  if (!m_tabs) return;
  const int clamped = std::clamp(index, 0, m_tabs->count() - 1);
  m_tabs->setCurrentIndex(clamped);
  if (clamped == 1) refreshConfigAndAliases();
  else if (clamped == 2) refreshCredentials();
}

core::git::GitConfigScope GitSetupConfigDialog::selectedScope() const {
  if (!m_scopeCombo) return core::git::GitConfigScope::Local;
  return static_cast<core::git::GitConfigScope>(m_scopeCombo->currentData().toInt());
}

void GitSetupConfigDialog::refreshConfigAndAliases() {
  const auto scope = selectedScope();
  if (scope == core::git::GitConfigScope::Local && m_repoRoot.isEmpty()) {
    if (m_configTable) m_configTable->setRowCount(0);
    m_statusLabel->setText(tr("Open a Git repository or switch scope to Global to inspect config."));
    return;
  }
  m_service->listConfig(m_repoRoot, scope);
  m_service->listAliases(m_repoRoot);
}

void GitSetupConfigDialog::refreshCredentials() {
  m_service->listCredentialHelpers(m_repoRoot);
}

void GitSetupConfigDialog::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QFont codeF = core::ThemeManager::codeFont();
  const int rowH = (std::max)(22, QFontMetrics(uiF).height() + 6);
  for (QTableWidget* tbl : {m_configTable, m_aliasTable, m_credTable}) {
    if (!tbl) continue;
    tbl->setFont(codeF);
    tbl->verticalHeader()->setDefaultSectionSize(rowH);
  }
  if (m_progressLog) m_progressLog->setFont(codeF);
  if (m_diagOutput) m_diagOutput->setFont(codeF);
  setStyleSheet(QStringLiteral(
      "QDialog#GitSetupConfigDialog { background-color: %1; color: %2; }"
      "QDialog#GitSetupConfigDialog QLabel#gitSetupStatusLabel { color: %3; }"
      "QDialog#GitSetupConfigDialog QLineEdit:focus, QDialog#GitSetupConfigDialog QComboBox:focus, "
      "QDialog#GitSetupConfigDialog QSpinBox:focus, QDialog#GitSetupConfigDialog QPushButton:focus, "
      "QDialog#GitSetupConfigDialog QTableWidget:focus { border: 1px solid %4; }")
                    .arg(pal.canvasHex, pal.textHex, pal.mutedTextHex, pal.accentHex));
}

}  // namespace gridlock::ui
