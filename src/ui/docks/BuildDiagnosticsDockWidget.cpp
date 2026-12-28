/**
 * @file BuildDiagnosticsDockWidget.cpp
 * @brief Implementation of BuildDiagnosticsDockWidget with non-blocking QProcess and diagnostic table filtering.
 */

#include "BuildDiagnosticsDockWidget.hpp"
#include "BuildDiagnosticsStyling.hpp"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextCursor>
#include <QTimer>
#include <QVBoxLayout>

#include "../../core/managers/ConfigManager.hpp"
#include "../../core/managers/ThemeManager.hpp"
#include "../../core/project/ToolchainProjectDetector.hpp"
#include "../../core/project/providers/BuildSystemRegistry.hpp"
#include "../../core/utils/WorkspaceSecurityGuard.hpp"
#include "../widgets/EmptyStateItemView.hpp"
#include "../../core/process/TrustedProcessRunner.hpp"

namespace gridlock::ui {

BuildDiagnosticsDockWidget::BuildDiagnosticsDockWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("BuildDiagnosticsDock"));
  const auto& cfg = core::ConfigManager::instance();
  m_colorizeRawLog = cfg.colorizeBuildRawLog();
  m_colorizeDiagnosticsTable = cfg.colorizeBuildDiagnosticsTable();
  setupUi();
  reloadStyle();
}

BuildDiagnosticsDockWidget::~BuildDiagnosticsDockWidget() {
  m_buildSettled = true;
  m_queueActive = false;
  m_pendingSteps.clear();
  if (m_process) {
    m_process->disconnect();
    core::process::TrustedProcessRunner::terminateProcessGroupSync(
        m_process.data(), m_process->processId(), 250, 2000);
    delete m_process;
    m_process.clear();
  }
  for (QProcess* childProc : findChildren<QProcess*>()) {
    if (!childProc) continue;
    childProc->disconnect();
    core::process::TrustedProcessRunner::terminateProcessGroupSync(
        childProc, childProc->processId(), 250, 2000);
    delete childProc;
  }
}

void BuildDiagnosticsDockWidget::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(6, 4, 6, 4);
  root->setSpacing(4);

  auto* actionRow = new QHBoxLayout();
  actionRow->setContentsMargins(4, 2, 4, 2);
  actionRow->setSpacing(6);

  m_profileCombo = new QComboBox(this);
  m_profileCombo->setObjectName(QStringLiteral("buildProfileCombo"));
  m_profileCombo->addItems(core::BuildProfileManager::availableProfiles());
  m_profileCombo->setToolTip(tr("Active Build Profile"));
  connect(m_profileCombo, &QComboBox::currentTextChanged, this, &BuildDiagnosticsDockWidget::profileSelected);

  m_buildBtn = new QPushButton(tr("Build"), this);
  m_buildBtn->setObjectName(QStringLiteral("buildDockBuildBtn"));
  m_buildBtn->setToolTip(tr("Build the active target incrementally"));
  m_rebuildBtn = new QPushButton(tr("Rebuild"), this);
  m_rebuildBtn->setObjectName(QStringLiteral("buildDockRebuildBtn"));
  m_rebuildBtn->setToolTip(tr("Clean and perform a full rebuild of the active target"));
  m_reconfigureBtn = new QPushButton(tr("Reconfigure"), this);
  m_reconfigureBtn->setObjectName(QStringLiteral("buildDockReconfigureBtn"));
  m_reconfigureBtn->setToolTip(tr("Reconfigure the build directory for the selected profile"));
  m_cleanBtn = new QPushButton(tr("Clean"), this);
  m_cleanBtn->setObjectName(QStringLiteral("buildDockCleanBtn"));
  m_cleanBtn->setToolTip(tr("Remove compiled build artifacts"));
  m_cancelBtn = new QPushButton(tr("Cancel"), this);
  m_cancelBtn->setObjectName(QStringLiteral("buildDockCancelBtn"));
  m_cancelBtn->setToolTip(tr("Cancel the active build (disabled while idle)"));
  m_cancelBtn->setEnabled(false);

  connect(m_buildBtn, &QPushButton::clicked, this, &BuildDiagnosticsDockWidget::buildActionRequested);
  connect(m_rebuildBtn, &QPushButton::clicked, this, &BuildDiagnosticsDockWidget::rebuildActionRequested);
  connect(m_reconfigureBtn, &QPushButton::clicked, this, &BuildDiagnosticsDockWidget::reconfigureActionRequested);
  connect(m_cleanBtn, &QPushButton::clicked, this, &BuildDiagnosticsDockWidget::cleanActionRequested);
  connect(m_cancelBtn, &QPushButton::clicked, this, &BuildDiagnosticsDockWidget::cancelBuild);

  m_errFilterBtn = new QPushButton(tr("Errors (0)"), this);
  m_errFilterBtn->setObjectName(QStringLiteral("buildFilterErrorsBtn"));
  m_errFilterBtn->setToolTip(tr("Show only compiler errors"));
  m_errFilterBtn->setCheckable(true);

  m_warnFilterBtn = new QPushButton(tr("Warnings (0)"), this);
  m_warnFilterBtn->setObjectName(QStringLiteral("buildFilterWarningsBtn"));
  m_warnFilterBtn->setToolTip(tr("Show only compiler warnings"));
  m_warnFilterBtn->setCheckable(true);

  m_allFilterBtn = new QPushButton(tr("All"), this);
  m_allFilterBtn->setObjectName(QStringLiteral("buildFilterAllBtn"));
  m_allFilterBtn->setToolTip(tr("Show all build diagnostics"));
  m_allFilterBtn->setCheckable(true);
  m_allFilterBtn->setChecked(true);

  auto setSeverityMode = [this](SeverityFilter mode) {
    m_severityFilter = mode;
    m_errFilterBtn->setChecked(mode == SeverityFilter::ErrorsOnly);
    m_warnFilterBtn->setChecked(mode == SeverityFilter::WarningsOnly);
    m_allFilterBtn->setChecked(mode == SeverityFilter::All);
    applyFilter();
  };
  connect(m_errFilterBtn, &QPushButton::clicked, this, [setSeverityMode]() { setSeverityMode(SeverityFilter::ErrorsOnly); });
  connect(m_warnFilterBtn, &QPushButton::clicked, this, [setSeverityMode]() { setSeverityMode(SeverityFilter::WarningsOnly); });
  connect(m_allFilterBtn, &QPushButton::clicked, this, [setSeverityMode]() { setSeverityMode(SeverityFilter::All); });

  m_textFilterEdit = new QLineEdit(this);
  m_textFilterEdit->setObjectName(QStringLiteral("buildFilterEdit"));
  m_textFilterEdit->setPlaceholderText(tr("Filter diagnostics..."));
  m_textFilterEdit->setClearButtonEnabled(true);
  connect(m_textFilterEdit, &QLineEdit::textChanged, this, &BuildDiagnosticsDockWidget::applyFilter);

  m_statusLabel = new QLabel(tr("Ready"), this);
  m_statusLabel->setObjectName(QStringLiteral("buildStatusLabel"));
  m_statusLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

  m_rawLogToggleBtn = new QPushButton(tr("Raw Log"), this);
  m_rawLogToggleBtn->setObjectName(QStringLiteral("buildToggleRawLogBtn"));
  m_rawLogToggleBtn->setToolTip(tr("Show or hide the raw build output log pane"));
  m_rawLogToggleBtn->setCheckable(true);
  m_rawLogToggleBtn->setChecked(true);

  actionRow->addWidget(new QLabel(tr("Profile:"), this));
  actionRow->addWidget(m_profileCombo);
  actionRow->addWidget(m_buildBtn);
  actionRow->addWidget(m_rebuildBtn);
  actionRow->addWidget(m_reconfigureBtn);
  actionRow->addWidget(m_cleanBtn);
  actionRow->addWidget(m_cancelBtn);
  actionRow->addStretch(1);
  actionRow->addWidget(m_statusLabel);
  root->addLayout(actionRow);

  auto* filterRow = new QHBoxLayout();
  filterRow->setContentsMargins(4, 0, 4, 2);
  filterRow->setSpacing(6);
  filterRow->addWidget(m_errFilterBtn);
  filterRow->addWidget(m_warnFilterBtn);
  filterRow->addWidget(m_allFilterBtn);
  filterRow->addWidget(m_textFilterEdit, 1);
  filterRow->addWidget(m_rawLogToggleBtn);
  root->addLayout(filterRow);

  m_contentSplitter = new QSplitter(Qt::Horizontal, this);
  m_contentSplitter->setObjectName(QStringLiteral("buildContentSplitter"));
  m_contentSplitter->setChildrenCollapsible(true);
  m_contentSplitter->setHandleWidth(5);

  m_table = new EmptyStateItemView<QTableWidget>(
      [this]() {
        if (!m_allDiagnostics.isEmpty() || !m_pluginDiagnostics.isEmpty()) {
          return tr("No build diagnostics match the active filter.");
        }
        return tr("No build diagnostics yet.\nRun Build to inspect compiler output.");
      },
      0, 4, m_contentSplitter);
  m_table->setObjectName(QStringLiteral("buildDiagnosticsTable"));
  m_table->setHorizontalHeaderLabels({tr("Severity"), tr("File"), tr("Line"), tr("Message")});
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_table->setSelectionMode(QAbstractItemView::SingleSelection);
  m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_table->setTextElideMode(Qt::ElideRight);
  m_table->setWordWrap(false);
  m_table->setMinimumWidth(0);
  m_table->verticalHeader()->setVisible(false);
  m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);

  auto activateRow = [this](int row, int) {
    if (!m_table || row < 0 || row >= m_table->rowCount()) return;
    auto* fileItem = m_table->item(row, 1);
    auto* lineItem = m_table->item(row, 2);
    if (!fileItem || !lineItem) return;
    const QString path = fileItem->data(Qt::UserRole).toString();
    const int line = lineItem->text().toInt();
    const int col = lineItem->data(Qt::UserRole).toInt();
    if (!path.isEmpty() && line > 0) emit diagnosticActivated(path, line, col);
  };
  connect(m_table, &QTableWidget::cellActivated, this, activateRow);

  m_rawLogView = new QPlainTextEdit(m_contentSplitter);
  m_rawLogView->setObjectName(QStringLiteral("buildRawLogView"));
  m_rawLogView->setReadOnly(true);
  m_rawLogView->setMaximumBlockCount(10000);
  m_rawLogView->setMinimumWidth(0);
  m_rawLogView->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  m_rawLogView->setFont(core::ThemeManager::codeFont());
  m_rawLogView->setVisible(true);

  m_contentSplitter->addWidget(m_table);
  m_contentSplitter->addWidget(m_rawLogView);
  m_contentSplitter->setStretchFactor(0, 55);
  m_contentSplitter->setStretchFactor(1, 45);
  root->addWidget(m_contentSplitter, 1);

  connect(m_contentSplitter, &QSplitter::splitterMoved, this, [this](int, int) {
    if (m_applyingDynamicSplit || !m_contentSplitter) return;
    m_userAdjustedSplitter = true;
    const QList<int> sz = m_contentSplitter->sizes();
    if (sz.size() >= 2) {
      if (sz[1] > 0) m_lastRightPaneWidth = sz[1];
      if (m_rawLogToggleBtn) {
        const QSignalBlocker blocker(m_rawLogToggleBtn);
        m_rawLogToggleBtn->setChecked(sz[1] > 0 && m_rawLogView && !m_rawLogView->isHidden());
      }
    }
  });

  connect(m_rawLogToggleBtn, &QPushButton::toggled, this, [this](bool visible) {
    if (!m_rawLogView || !m_contentSplitter) return;
    if (!visible) {
      const QList<int> sz = m_contentSplitter->sizes();
      if (sz.size() >= 2 && sz[1] > 0) m_lastRightPaneWidth = sz[1];
      m_rawLogView->setVisible(false);
      return;
    }
    m_rawLogView->setVisible(true);
    if (m_userAdjustedSplitter && m_lastRightPaneWidth > 0) {
      const int totalW = (std::max)(m_contentSplitter->width(), width() > 100 ? width() : 1000);
      const int rightW = std::clamp(m_lastRightPaneWidth, 120, (std::max)(120, totalW - 120));
      m_applyingDynamicSplit = true;
      m_contentSplitter->setSizes({(std::max)(0, totalW - rightW), rightW});
      m_applyingDynamicSplit = false;
    } else {
      applyDynamicSplitterProportions(true);
    }
  });
  applyDynamicSplitterProportions(true);
}

void BuildDiagnosticsDockWidget::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (!m_userAdjustedSplitter) applyDynamicSplitterProportions();
}

void BuildDiagnosticsDockWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  if (!m_userAdjustedSplitter) applyDynamicSplitterProportions();
}

void BuildDiagnosticsDockWidget::applyDynamicSplitterProportions(bool force) {
  if (!m_contentSplitter || (!force && m_userAdjustedSplitter)) return;
  if (m_rawLogToggleBtn && !m_rawLogToggleBtn->isChecked()) return;
  const int totalW = (std::max)(m_contentSplitter->width(), width() > 100 ? width() : 1000);
  const bool hasDiagnostics = !m_allDiagnostics.isEmpty();
  const QFontMetrics hdrFm = m_table ? m_table->horizontalHeader()->fontMetrics() : fontMetrics();
  const int fixedColsW =
      m_table ? (m_table->columnWidth(0) + m_table->columnWidth(1) + m_table->columnWidth(2))
              : (hdrFm.horizontalAdvance(tr("Severity")) + hdrFm.horizontalAdvance(tr("File")) +
                 hdrFm.horizontalAdvance(tr("Line")) + 72);
  const int minHeaderRowW = fixedColsW + hdrFm.horizontalAdvance(tr("Message")) + 28;
  int leftW = hasDiagnostics ? (totalW * 55) / 100 : (totalW * 30) / 100;
  leftW = (std::max)(leftW, (std::min)(minHeaderRowW, (totalW * 55) / 100));
  const int rightW = (std::max)(1, totalW - leftW);
  m_applyingDynamicSplit = true;
  if (m_rawLogView && m_rawLogView->isHidden()) m_rawLogView->setVisible(true);
  m_contentSplitter->setSizes({leftW, rightW});
  m_applyingDynamicSplit = false;
}

QString BuildDiagnosticsDockWidget::rawLogText() const {
  return m_rawLogView ? m_rawLogView->toPlainText() : QString();
}

void BuildDiagnosticsDockWidget::setColorizeRawLog(bool enabled) {
  if (m_colorizeRawLog == enabled) return;
  m_colorizeRawLog = enabled;
  rerenderRawLog();
}

void BuildDiagnosticsDockWidget::setColorizeDiagnosticsTable(bool enabled) {
  if (m_colorizeDiagnosticsTable == enabled) return;
  m_colorizeDiagnosticsTable = enabled;
  applyFilter();
}

void BuildDiagnosticsDockWidget::refreshColorizationSettings() {
  const auto& cfg = core::ConfigManager::instance();
  const bool nextRaw = cfg.colorizeBuildRawLog();
  const bool nextTable = cfg.colorizeBuildDiagnosticsTable();
  const bool rawChanged = (m_colorizeRawLog != nextRaw);
  const bool tableChanged = (m_colorizeDiagnosticsTable != nextTable);
  m_colorizeRawLog = nextRaw;
  m_colorizeDiagnosticsTable = nextTable;
  if (rawChanged) rerenderRawLog();
  if (tableChanged) applyFilter();
}

void BuildDiagnosticsDockWidget::applyBuildColorEnvironment(QProcessEnvironment& env,
                                                            QStringList& args,
                                                            const QString& program,
                                                            bool colorizeEnabled,
                                                            bool workspaceTrusted) {
  applyBuildSubprocessColorEnv(env, args, program, colorizeEnabled, workspaceTrusted);
}

void BuildDiagnosticsDockWidget::appendRawLogChunk(const QString& rawChunk, bool appendNewline) {
  if (rawChunk.isEmpty()) return;
  const QString safeSgr = core::text::sanitizePreservingAnsiSgr(rawChunk);
  if (safeSgr.isEmpty()) return;
  m_rawLogChunks.append(appendNewline ? (safeSgr + QLatin1Char('\n')) : safeSgr);
  while (m_rawLogChunks.size() > 10000) m_rawLogChunks.removeFirst();
  if (!m_rawLogView) return;
  const auto pal = core::ThemeManager::activePalette();
  const bool effectiveColor = m_colorizeRawLog && !core::text::isNoColorEnvironmentSet();
  QTextCursor cur(m_rawLogView->document());
  cur.movePosition(QTextCursor::End);
  QTextCharFormat baseFmt;
  baseFmt.setForeground(QColor(pal.textHex));
  if (!m_rawLogView->document()->isEmpty() && appendNewline) {
    cur.insertText(QStringLiteral("\n"), baseFmt);
  }
  core::text::appendAnsiFormattedText(cur, safeSgr, effectiveColor, pal, baseFmt, &m_rawLogAnsiState);
}

void BuildDiagnosticsDockWidget::rerenderRawLog() {
  if (!m_rawLogView) return;
  const auto pal = core::ThemeManager::activePalette();
  const bool effectiveColor = m_colorizeRawLog && !core::text::isNoColorEnvironmentSet();
  m_rawLogAnsiState.reset();
  m_rawLogView->setUpdatesEnabled(false);
  m_rawLogView->clear();
  QTextCursor cur(m_rawLogView->document());
  QTextCharFormat baseFmt;
  baseFmt.setForeground(QColor(pal.textHex));
  bool first = true;
  for (const QString& entry : m_rawLogChunks) {
    QString trimmedEntry = entry;
    const bool hadNl = trimmedEntry.endsWith(QLatin1Char('\n'));
    if (hadNl) trimmedEntry.chop(1);
    if (!first && hadNl) cur.insertText(QStringLiteral("\n"), baseFmt);
    core::text::appendAnsiFormattedText(cur, trimmedEntry, effectiveColor, pal, baseFmt, &m_rawLogAnsiState);
    first = false;
  }
  m_rawLogView->setUpdatesEnabled(true);
}

bool BuildDiagnosticsDockWidget::isBuildRunning() const {
  return m_queueActive || (m_process && m_process->state() != QProcess::NotRunning);
}

QString BuildDiagnosticsDockWidget::buildSubprocessPath(const QString& currentPath) {
  const QChar sep = QDir::listSeparator();
  QStringList entries;
  for (const QString& raw : currentPath.split(sep, Qt::SkipEmptyParts)) {
    const QString trimmed = raw.trimmed();
    if (!trimmed.isEmpty() && !entries.contains(trimmed)) {
      entries.append(trimmed);
    }
  }
  static const QStringList kFallbackDirs = {
      QStringLiteral("/usr/lib64/openmpi/bin"), QStringLiteral("/usr/lib/openmpi/bin"),
      QStringLiteral("/usr/lib64/mpich/bin"),   QStringLiteral("/usr/lib/mpich/bin"),
      QStringLiteral("/usr/local/bin"),         QStringLiteral("/usr/bin")};
  for (const QString& dir : kFallbackDirs) {
    if (!entries.contains(dir)) {
      entries.append(dir);
    }
  }
  return entries.join(sep);
}

QString BuildDiagnosticsDockWidget::selectedProfile() const {
  return m_profileCombo ? m_profileCombo->currentText() : QStringLiteral("Debug");
}

void BuildDiagnosticsDockWidget::setSelectedProfile(const QString& profileName) {
  if (!m_profileCombo) return;
  const QSignalBlocker blocker(m_profileCombo);
  const int idx = m_profileCombo->findText(profileName, Qt::MatchFixedString);
  m_profileCombo->setCurrentIndex(idx >= 0 ? idx : 0);
}

void BuildDiagnosticsDockWidget::setWorkspaceContext(const QString& workspaceRoot,
                                                     const QString& configuredBuildDir) {
  m_workspaceRoot = workspaceRoot.trimmed();
  m_configuredBuildDir = configuredBuildDir.trimmed();
}

void BuildDiagnosticsDockWidget::showStatusDiagnostic(const QString& statusText,
                                                      const QString& detailMessage,
                                                      const QString& filePath) {
  if (isBuildRunning()) cancelBuild();
  m_parser.clear();
  m_allDiagnostics.clear();
  m_errorCount = 0;
  m_warningCount = 0;
  if (m_table) m_table->setRowCount(0);
  m_rawLogChunks.clear();
  m_rawLogAnsiState.reset();
  if (m_rawLogView) {
    m_rawLogView->clear();
    if (!detailMessage.isEmpty()) appendRawLogChunk(detailMessage);
  }
  if (m_rawLogToggleBtn && !m_rawLogToggleBtn->isChecked()) {
    m_rawLogToggleBtn->setChecked(true);
  }
  if (!detailMessage.isEmpty()) {
    core::CompilerDiagnostic diag;
    diag.filePath = filePath;
    diag.line = 1;
    diag.column = 1;
    diag.severity = core::DiagnosticSeverity::Note;
    diag.message = detailMessage;
    m_allDiagnostics.append(diag);
  }
  updateSummaryCounts();
  applyFilter();
  applyDynamicSplitterProportions();
  if (m_statusLabel) m_statusLabel->setText(statusText);
  emit diagnosticsUpdated(this->diagnostics());
}

bool BuildDiagnosticsDockWidget::reconfigureProject(const QString& targetPath) {
  const QString wsRoot = !m_workspaceRoot.isEmpty() ? m_workspaceRoot : QDir::currentPath();
  const QString probe = !targetPath.trimmed().isEmpty() ? targetPath.trimmed() : wsRoot;
  const auto& reg = core::BuildSystemRegistry::instance();
  const QString overrideId = core::BuildProfileManager::resolveBuildSystemOverride(wsRoot);
  const core::BuildDetectionMatch match = reg.detectBest(probe, wsRoot, overrideId);
  const QString projRoot =
      match.matched && !match.projectRoot.isEmpty() ? match.projectRoot
                                                    : core::BuildProfileManager::resolveProjectRoot(probe, wsRoot);
  const auto provider = match.matched ? reg.providerById(match.providerId) : nullptr;
  if (!provider || !provider->supportsReconfigure()) {
    showStatusDiagnostic(
        tr("Reconfigure Unavailable (no Meson, CMake, Autotools, Xmake, or Spack project)"),
        tr("No reconfigurable build manifest found in %1. Reconfigure Build Directory requires a provider that supports configure/reconfigure.")
            .arg(projRoot),
        projRoot);
    return false;
  }
  const auto prof = core::BuildProfileManager::profileFromString(selectedProfile());
  const bool alreadyConfigured = provider->isBuildDirectoryConfigured(projRoot, m_configuredBuildDir);
  QString err;
  core::BuildContext ctx;
  ctx.targetPath = probe;
  ctx.workspaceRoot = wsRoot;
  ctx.projectRoot = projRoot;
  ctx.configuredBuildDir = m_configuredBuildDir;
  ctx.profile = prof;
  ctx.reconfigure = alreadyConfigured;
  ctx.fallbackIfUnconfigured = true;
  ctx.buildSystemOverride = overrideId;
  ctx.errorOut = &err;
  const QVector<core::BuildCommandSpec> steps = provider->configureSteps(ctx);
  if (steps.isEmpty()) {
    if (!err.isEmpty()) {
      showStatusDiagnostic(err.contains(QStringLiteral("untrusted"), Qt::CaseInsensitive)
                               ? tr("Workspace Untrusted")
                               : tr("Reconfigure Blocked"),
                           err, projRoot);
    }
    return false;
  }
  if (m_rawLogToggleBtn && !m_rawLogToggleBtn->isChecked()) {
    m_rawLogToggleBtn->setChecked(true);
  }
  const QString sysName = provider->displayName();
  const QString label = alreadyConfigured ? tr("RECONFIGURING [%1]").arg(sysName)
                                          : tr("CONFIGURING [%1]").arg(sysName);
  startBuildQueue(steps, label);
  return true;
}

void BuildDiagnosticsDockWidget::clearDiagnostics() {
  m_parser.clear();
  m_allDiagnostics.clear();
  m_rawLogChunks.clear();
  m_rawLogAnsiState.reset();
  if (m_rawLogView) m_rawLogView->clear();
  updateSummaryCounts();
  applyFilter();
  applyDynamicSplitterProportions();
  emit diagnosticsUpdated(this->diagnostics());
}

void BuildDiagnosticsDockWidget::startBuildCommand(const core::BuildCommandSpec& spec, const QString& statusLabel) {
  startBuildQueue({spec}, statusLabel);
}

void BuildDiagnosticsDockWidget::startBuildQueue(const QVector<core::BuildCommandSpec>& steps,
                                                 const QString& statusLabel) {
  if (isBuildRunning()) cancelBuild();

  m_pendingSteps.clear();
  auto appendFlattened = [this](const auto& self, const core::BuildCommandSpec& s) -> void {
    core::BuildCommandSpec head = s;
    const QVector<core::BuildCommandSpec> tail = head.chainedSteps;
    head.chainedSteps.clear();
    if (!head.isEmpty()) {
      m_pendingSteps.append(head);
    }
    for (const auto& sub : tail) {
      self(self, sub);
    }
  };
  for (const auto& s : steps) {
    appendFlattened(appendFlattened, s);
  }

  m_buildSettled = false;
  m_parser.clear();
  m_allDiagnostics.clear();
  m_errorCount = 0;
  m_warningCount = 0;
  if (m_table) m_table->setRowCount(0);
  m_rawLogChunks.clear();
  m_rawLogAnsiState.reset();
  if (m_rawLogView) m_rawLogView->clear();
  updateSummaryCounts();
  applyDynamicSplitterProportions();

  if (m_pendingSteps.isEmpty()) {
    m_activeSpec = {};
    m_queueActive = false;
    finishBuild(-1, QProcess::CrashExit, true, tr("No executable build command specified."));
    return;
  }

  m_queueActive = true;
  m_activeStatusLabel = statusLabel.isEmpty() ? tr("Building...") : statusLabel;
  updateRunningUiState(true);
  if (m_statusLabel) m_statusLabel->setText(m_activeStatusLabel);
  emit buildStarted(m_activeStatusLabel);
  startNextQueuedStep();
}

void BuildDiagnosticsDockWidget::startNextQueuedStep() {
  if (m_buildSettled || !m_queueActive) return;
  if (m_pendingSteps.isEmpty()) {
    finishBuild(0, QProcess::NormalExit, false);
    return;
  }

  m_activeSpec = m_pendingSteps.takeFirst();
  if (!m_activeSpec.workingDirectory.isEmpty()) {
    m_parser.setBaseDirectory(m_activeSpec.workingDirectory);
  }
  if (!m_activeSpec.displayLabel.isEmpty() && m_statusLabel) {
    m_statusLabel->setText(m_activeSpec.displayLabel);
  }

  // Handle validated in-workspace file removal directly via QFile::remove (never spawning `rm -f`).
  if (!m_activeSpec.fileToRemove.isEmpty() && m_activeSpec.program.isEmpty()) {
    const QString removePath = m_activeSpec.fileToRemove;
    const QString wsRoot = !m_activeSpec.workspaceRoot.trimmed().isEmpty() ? m_activeSpec.workspaceRoot
                                                                           : m_workspaceRoot;
    QString validatedPath;
    QString err;
    if (!core::utils::WorkspaceSecurityGuard::validatePathWithinWorkspace(removePath, wsRoot, &validatedPath,
                                                                          &err, false)) {
      if (m_rawLogView) {
        appendRawLogChunk(QStringLiteral("[Clean Blocked] %1").arg(err));
      }
      m_pendingSteps.clear();
      QTimer::singleShot(0, this, [this, err]() { finishBuild(-1, QProcess::CrashExit, true, err); });
      return;
    }
    if (m_rawLogView) {
      appendRawLogChunk(
          QStringLiteral("$ remove %1").arg(core::utils::WorkspaceSecurityGuard::shellQuotePosix(validatedPath)));
    }
    bool removedOk = true;
    QString removeErr;
    const QFileInfo fi(validatedPath);
    if (fi.exists() || fi.isSymLink()) {
      QFile target(validatedPath);
      if (!target.remove()) {
        removedOk = false;
        removeErr = QStringLiteral("Failed to remove '%1': %2").arg(validatedPath, target.errorString());
      }
    }
    if (!removedOk) {
      if (m_rawLogView) appendRawLogChunk(QStringLiteral("[Clean Failed] %1").arg(removeErr));
      m_pendingSteps.clear();
      QTimer::singleShot(0, this, [this, removeErr]() { finishBuild(-1, QProcess::CrashExit, true, removeErr); });
      return;
    }
    QTimer::singleShot(0, this, [this]() { startNextQueuedStep(); });
    return;
  }

  if (m_activeSpec.program.isEmpty()) {
    const QString err = tr("Refused to execute build step with empty program (shell fallback disabled).");
    if (m_rawLogView) appendRawLogChunk(QStringLiteral("[Build Failed] %1").arg(err));
    m_pendingSteps.clear();
    QTimer::singleShot(0, this, [this, err]() { finishBuild(-1, QProcess::CrashExit, true, err); });
    return;
  }

  if (m_rawLogView) {
    const QString preview =
        core::utils::WorkspaceSecurityGuard::formatShellCommandPreview(m_activeSpec.program, m_activeSpec.arguments);
    if (!preview.isEmpty()) appendRawLogChunk(QStringLiteral("$ %1").arg(preview));
  }

  auto* proc = new QProcess(this);
  m_process = proc;
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("PATH"), buildSubprocessPath(env.value(QStringLiteral("PATH"))));
  for (auto it = m_activeSpec.environmentOverrides.constBegin(); it != m_activeSpec.environmentOverrides.constEnd();
       ++it) {
    if (!it.key().trimmed().isEmpty()) {
      env.insert(it.key().trimmed(), it.value());
    }
  }
  QStringList effectiveArgs = m_activeSpec.arguments;
  const QString wsRootForTrust = !m_activeSpec.workspaceRoot.trimmed().isEmpty()
                                     ? m_activeSpec.workspaceRoot.trimmed()
                                     : m_workspaceRoot.trimmed();
  const bool trustedForColor =
      !wsRootForTrust.isEmpty() && core::ConfigManager::instance().isWorkspaceTrusted(wsRootForTrust);
  applyBuildColorEnvironment(env, effectiveArgs, m_activeSpec.program,
                             m_colorizeRawLog && !core::text::isNoColorEnvironmentSet(), trustedForColor);
  proc->setProcessEnvironment(env);
  proc->setProcessChannelMode(QProcess::MergedChannels);
  if (!m_activeSpec.workingDirectory.isEmpty()) proc->setWorkingDirectory(m_activeSpec.workingDirectory);

  connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
    if (proc && proc == m_process) handleProcessOutput(QString::fromUtf8(proc->readAllStandardOutput()));
  });
  connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError err) {
    if (proc == m_process && err == QProcess::FailedToStart) {
      const QString msg = tr("Failed to start '%1': %2 (verify '%1' is installed and on PATH).")
                              .arg(m_activeSpec.program, proc->errorString());
      finishBuild(-1, QProcess::CrashExit, true, msg);
    }
  });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, proc](int code, QProcess::ExitStatus status) {
            if (proc != m_process) return;
            const QString tail = QString::fromUtf8(proc->readAllStandardOutput());
            if (!tail.isEmpty()) handleProcessOutput(tail);
            if (status == QProcess::NormalExit && code == 0 && !m_pendingSteps.isEmpty()) {
              proc->deleteLater();
              m_process.clear();
              startNextQueuedStep();
              return;
            }
            finishBuild(code, status, false);
          });

  core::process::TrustedProcessRunner::configureChildProcessGroup(proc);
  proc->start(m_activeSpec.program, effectiveArgs);
}

void BuildDiagnosticsDockWidget::cancelBuild() {
  if (!m_process && !m_queueActive) return;
  m_pendingSteps.clear();
  m_queueActive = false;
  m_buildSettled = true;
  if (m_process) {
    QProcess* proc = m_process.data();
    m_process.clear();
    core::process::TrustedProcessRunner::terminateProcessGroupAsync(proc, proc->processId(), 250);
  }
  if (m_statusLabel) m_statusLabel->setText(tr("Cancelled"));
  updateRunningUiState(false);
  emit buildFinished(false, -1, m_activeSpec);
}

void BuildDiagnosticsDockWidget::handleProcessOutput(const QString& chunk) {
  if (chunk.isEmpty()) return;
  const QString sgrChunk = core::text::sanitizePreservingAnsiSgr(chunk);
  const QString plainChunk = core::text::stripAnsi(chunk);
  if (sgrChunk.isEmpty() && plainChunk.isEmpty()) return;
  if (!sgrChunk.trimmed().isEmpty()) {
    appendRawLogChunk(sgrChunk.trimmed());
  }
  const int prevCount = m_allDiagnostics.size();
  m_parser.feedChunk(plainChunk);
  m_allDiagnostics = m_parser.diagnostics();
  if (m_allDiagnostics.size() != prevCount) {
    updateSummaryCounts();
    applyFilter();
    if (prevCount == 0 && !m_allDiagnostics.isEmpty()) applyDynamicSplitterProportions();
    emit diagnosticsUpdated(this->diagnostics());
  }
}

void BuildDiagnosticsDockWidget::finishBuild(int exitCode, QProcess::ExitStatus exitStatus, bool failedToStart,
                                             const QString& startErrorText) {
  if (m_buildSettled) return;
  m_buildSettled = true;
  m_queueActive = false;
  m_pendingSteps.clear();
  if (m_process) {
    const QString tail = QString::fromUtf8(m_process->readAllStandardOutput());
    if (!tail.isEmpty()) handleProcessOutput(tail);
    m_parser.flush();
    m_allDiagnostics = m_parser.diagnostics();
    m_process->deleteLater();
    m_process.clear();
  } else {
    m_parser.flush();
    m_allDiagnostics = m_parser.diagnostics();
  }
  if (failedToStart && !startErrorText.isEmpty() && m_rawLogView) {
    appendRawLogChunk(QStringLiteral("[Build Failed] %1").arg(startErrorText));
  }
  updateRunningUiState(false);
  updateSummaryCounts();
  applyFilter();
  applyDynamicSplitterProportions();
  emit diagnosticsUpdated(this->diagnostics());

  const bool ok = (!failedToStart && exitStatus == QProcess::NormalExit && exitCode == 0);
  if (!ok && m_rawLogView) {
    const QString logText = m_rawLogView->toPlainText();
    if (logText.contains(QStringLiteral("Permission denied"), Qt::CaseInsensitive) ||
        logText.contains(QStringLiteral("Read-only file system"), Qt::CaseInsensitive) ||
        logText.contains(QStringLiteral("PermissionError"), Qt::CaseInsensitive)) {
      const QString hintDir = !m_activeSpec.workingDirectory.isEmpty()
                                  ? m_activeSpec.workingDirectory
                                  : m_workspaceRoot;
      appendRawLogChunk(
          tr("\n[GridLock Hint] Build directory write permission denied. "
             "If a previous install ran with sudo, fix ownership with:\n"
             "  sudo chown -R $USER:$USER \"%1/builddir\"\n"
             "Or configure a separate writable build directory in Build Settings.")
              .arg(hintDir));
    }
  }
  if (m_statusLabel) {
    if (ok) {
      m_statusLabel->setText(tr("Build Succeeded"));
    } else if (failedToStart && !m_activeSpec.program.isEmpty()) {
      m_statusLabel->setText(tr("Failed to start '%1'").arg(m_activeSpec.program));
    } else {
      m_statusLabel->setText(tr("Build Failed (exit %1)").arg(exitCode));
    }
  }
  emit buildFinished(ok, exitCode, m_activeSpec);
}

void BuildDiagnosticsDockWidget::updateRunningUiState(bool running) {
  if (m_buildBtn) m_buildBtn->setEnabled(!running);
  if (m_rebuildBtn) m_rebuildBtn->setEnabled(!running);
  if (m_reconfigureBtn) m_reconfigureBtn->setEnabled(!running);
  if (m_cleanBtn) m_cleanBtn->setEnabled(!running);
  if (m_cancelBtn) {
    m_cancelBtn->setEnabled(running);
    m_cancelBtn->setToolTip(running ? tr("Cancel the currently running build")
                                    : tr("Cancel the active build (disabled while idle)"));
  }
}

QVector<core::CompilerDiagnostic> BuildDiagnosticsDockWidget::diagnostics() const {
  QVector<core::CompilerDiagnostic> combined = m_allDiagnostics;
  combined.append(m_pluginDiagnostics);
  return combined;
}

void BuildDiagnosticsDockWidget::setPluginDiagnostics(const QVector<core::CompilerDiagnostic>& diagnostics) {
  m_pluginDiagnostics = diagnostics;
  updateSummaryCounts();
  applyFilter();
  applyDynamicSplitterProportions();
  emit diagnosticsUpdated(this->diagnostics());
}

void BuildDiagnosticsDockWidget::updateSummaryCounts() {
  int errs = 0;
  int warns = 0;
  auto countVec = [&](const QVector<core::CompilerDiagnostic>& vec) {
    for (const auto& d : vec) {
      if (d.severity == core::DiagnosticSeverity::Error) ++errs;
      else if (d.severity == core::DiagnosticSeverity::Warning) ++warns;
    }
  };
  countVec(m_allDiagnostics);
  countVec(m_pluginDiagnostics);
  m_errorCount = errs;
  m_warningCount = warns;
  if (m_errFilterBtn) m_errFilterBtn->setText(tr("Errors (%1)").arg(errs));
  if (m_warnFilterBtn) m_warnFilterBtn->setText(tr("Warnings (%1)").arg(warns));
}

void BuildDiagnosticsDockWidget::applyFilter() {
  if (!m_table) return;
  const QString needle = m_textFilterEdit ? m_textFilterEdit->text().trimmed() : QString();
  m_table->setRowCount(0);
  const auto pal = core::ThemeManager::activePalette();
  const auto combined = diagnostics();
  for (const auto& d : combined) {
    if (m_severityFilter == SeverityFilter::ErrorsOnly && d.severity != core::DiagnosticSeverity::Error) continue;
    if (m_severityFilter == SeverityFilter::WarningsOnly && d.severity != core::DiagnosticSeverity::Warning) continue;
    if (!needle.isEmpty() && !d.filePath.contains(needle, Qt::CaseInsensitive) &&
        !d.message.contains(needle, Qt::CaseInsensitive) &&
        !d.code.contains(needle, Qt::CaseInsensitive)) {
      continue;
    }
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    const QString sevText = (d.severity == core::DiagnosticSeverity::Error)
                                ? tr("Error")
                                : (d.severity == core::DiagnosticSeverity::Warning ? tr("Warning") : tr("Note"));
    auto* sevItem = new QTableWidgetItem(makeBuildSeverityBadgeIcon(d.severity, pal, m_colorizeDiagnosticsTable), sevText);
    if (m_colorizeDiagnosticsTable) {
      const QColor sevColor = (d.severity == core::DiagnosticSeverity::Error)
                                  ? QColor(pal.errorHex)
                                  : (d.severity == core::DiagnosticSeverity::Warning
                                         ? QColor(pal.warningHex)
                                         : QColor(pal.infoHex));
      sevItem->setForeground(sevColor);
      if (d.severity == core::DiagnosticSeverity::Error && QColor(pal.errorBgHex).isValid()) {
        sevItem->setBackground(QColor(pal.errorBgHex));
      } else if (d.severity == core::DiagnosticSeverity::Warning && QColor(pal.warningBgHex).isValid()) {
        sevItem->setBackground(QColor(pal.warningBgHex));
      }
      QFont sevFont = sevItem->font();
      sevFont.setWeight((d.severity == core::DiagnosticSeverity::Error ||
                         d.severity == core::DiagnosticSeverity::Warning)
                            ? QFont::DemiBold
                            : QFont::Normal);
      sevItem->setFont(sevFont);
    } else {
      sevItem->setForeground(QColor(pal.textHex));
    }
    auto* fileItem = new QTableWidgetItem(QFileInfo(d.filePath).fileName().isEmpty() ? d.filePath : QFileInfo(d.filePath).fileName());
    fileItem->setData(Qt::UserRole, d.filePath);
    fileItem->setToolTip(d.filePath);
    auto* lineItem = new QTableWidgetItem(QString::number(d.line));
    lineItem->setData(Qt::UserRole, (std::max)(0, d.column - 1));
    const QString displayMsg =
        (!d.code.isEmpty() && !d.message.contains(d.code))
            ? QStringLiteral("[%1] %2").arg(d.code, d.message)
            : d.message;
    auto* msgItem = new QTableWidgetItem(displayMsg);
    msgItem->setToolTip(displayMsg);
    m_table->setItem(row, 0, sevItem);
    m_table->setItem(row, 1, fileItem);
    m_table->setItem(row, 2, lineItem);
    m_table->setItem(row, 3, msgItem);
  }
}

void BuildDiagnosticsDockWidget::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  if (m_rawLogView) m_rawLogView->setFont(core::ThemeManager::codeFont());
  QFont toggleActiveFont = core::ThemeManager::uiFont();
  toggleActiveFont.setWeight(QFont::DemiBold);
  const QFontMetrics toggleFm(toggleActiveFont);
  if (m_rawLogToggleBtn) {
    m_rawLogToggleBtn->setMinimumWidth(toggleFm.horizontalAdvance(m_rawLogToggleBtn->text()) + 24);
  }
  if (m_allFilterBtn) {
    m_allFilterBtn->setMinimumWidth(toggleFm.horizontalAdvance(m_allFilterBtn->text()) + 24);
  }
  setStyleSheet(buildDiagnosticsDockStyleSheet(pal));
  rerenderRawLog();
  applyFilter();
}

}  // namespace gridlock::ui
