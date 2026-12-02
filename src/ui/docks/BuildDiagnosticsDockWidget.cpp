/**
 * @file BuildDiagnosticsDockWidget.cpp
 * @brief Implementation of BuildDiagnosticsDockWidget with non-blocking QProcess and diagnostic table filtering.
 */

#include "BuildDiagnosticsDockWidget.hpp"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include "../../core/managers/ThemeManager.hpp"

namespace gridlock::ui {

BuildDiagnosticsDockWidget::BuildDiagnosticsDockWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("BuildDiagnosticsDock"));
  setupUi();
  reloadStyle();
}

BuildDiagnosticsDockWidget::~BuildDiagnosticsDockWidget() {
  m_buildSettled = true;
  if (m_process) {
    m_process->disconnect();
    if (m_process->state() != QProcess::NotRunning) {
      m_process->kill();
      m_process->waitForFinished(2000);
    }
    delete m_process;
    m_process.clear();
  }
}

void BuildDiagnosticsDockWidget::setupUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(6, 4, 6, 4);
  root->setSpacing(4);

  auto* topBar = new QHBoxLayout();
  topBar->setContentsMargins(0, 0, 0, 0);
  topBar->setSpacing(6);

  m_profileCombo = new QComboBox(this);
  m_profileCombo->setObjectName(QStringLiteral("buildProfileCombo"));
  m_profileCombo->addItems(core::BuildProfileManager::availableProfiles());
  m_profileCombo->setToolTip(tr("Active Build Profile"));
  connect(m_profileCombo, &QComboBox::currentTextChanged, this, &BuildDiagnosticsDockWidget::profileSelected);

  m_buildBtn = new QPushButton(tr("Build"), this);
  m_buildBtn->setObjectName(QStringLiteral("buildDockBuildBtn"));
  m_rebuildBtn = new QPushButton(tr("Rebuild"), this);
  m_rebuildBtn->setObjectName(QStringLiteral("buildDockRebuildBtn"));
  m_reconfigureBtn = new QPushButton(tr("Reconfigure"), this);
  m_reconfigureBtn->setObjectName(QStringLiteral("buildDockReconfigureBtn"));
  m_cleanBtn = new QPushButton(tr("Clean"), this);
  m_cleanBtn->setObjectName(QStringLiteral("buildDockCleanBtn"));
  m_cancelBtn = new QPushButton(tr("Cancel"), this);
  m_cancelBtn->setObjectName(QStringLiteral("buildDockCancelBtn"));
  m_cancelBtn->setEnabled(false);

  connect(m_buildBtn, &QPushButton::clicked, this, &BuildDiagnosticsDockWidget::buildActionRequested);
  connect(m_rebuildBtn, &QPushButton::clicked, this, &BuildDiagnosticsDockWidget::rebuildActionRequested);
  connect(m_reconfigureBtn, &QPushButton::clicked, this, &BuildDiagnosticsDockWidget::reconfigureActionRequested);
  connect(m_cleanBtn, &QPushButton::clicked, this, &BuildDiagnosticsDockWidget::cleanActionRequested);
  connect(m_cancelBtn, &QPushButton::clicked, this, &BuildDiagnosticsDockWidget::cancelBuild);

  m_errFilterBtn = new QPushButton(tr("Errors (0)"), this);
  m_errFilterBtn->setObjectName(QStringLiteral("buildFilterErrorsBtn"));
  m_errFilterBtn->setCheckable(true);

  m_warnFilterBtn = new QPushButton(tr("Warnings (0)"), this);
  m_warnFilterBtn->setObjectName(QStringLiteral("buildFilterWarningsBtn"));
  m_warnFilterBtn->setCheckable(true);

  m_allFilterBtn = new QPushButton(tr("All"), this);
  m_allFilterBtn->setObjectName(QStringLiteral("buildFilterAllBtn"));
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
  connect(m_textFilterEdit, &QLineEdit::textChanged, this, &BuildDiagnosticsDockWidget::applyFilter);

  m_statusLabel = new QLabel(tr("Ready"), this);
  m_statusLabel->setObjectName(QStringLiteral("buildStatusLabel"));

  m_rawLogToggleBtn = new QPushButton(tr("Raw Log"), this);
  m_rawLogToggleBtn->setObjectName(QStringLiteral("buildRawLogToggleBtn"));
  m_rawLogToggleBtn->setCheckable(true);
  m_rawLogToggleBtn->setChecked(false);

  topBar->addWidget(new QLabel(tr("Profile:"), this));
  topBar->addWidget(m_profileCombo);
  topBar->addWidget(m_buildBtn);
  topBar->addWidget(m_rebuildBtn);
  topBar->addWidget(m_reconfigureBtn);
  topBar->addWidget(m_cleanBtn);
  topBar->addWidget(m_cancelBtn);
  topBar->addSpacing(8);
  topBar->addWidget(m_errFilterBtn);
  topBar->addWidget(m_warnFilterBtn);
  topBar->addWidget(m_allFilterBtn);
  topBar->addWidget(m_textFilterEdit, 1);
  topBar->addWidget(m_statusLabel);
  topBar->addWidget(m_rawLogToggleBtn);
  root->addLayout(topBar);

  m_table = new QTableWidget(0, 4, this);
  m_table->setObjectName(QStringLiteral("buildDiagnosticsTable"));
  m_table->setHorizontalHeaderLabels({tr("Severity"), tr("File"), tr("Line"), tr("Message")});
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_table->setSelectionMode(QAbstractItemView::SingleSelection);
  m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_table->verticalHeader()->setVisible(false);
  m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
  root->addWidget(m_table, 1);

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
  connect(m_table, &QTableWidget::cellDoubleClicked, this, activateRow);

  m_rawLogView = new QPlainTextEdit(this);
  m_rawLogView->setObjectName(QStringLiteral("buildRawLogView"));
  m_rawLogView->setReadOnly(true);
  m_rawLogView->setMaximumBlockCount(10000);
  m_rawLogView->setVisible(false);
  m_rawLogView->setFixedHeight(130);
  root->addWidget(m_rawLogView);

  connect(m_rawLogToggleBtn, &QPushButton::toggled, m_rawLogView, &QWidget::setVisible);
}

bool BuildDiagnosticsDockWidget::isBuildRunning() const {
  return m_process && m_process->state() != QProcess::NotRunning;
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
  if (m_rawLogView) {
    m_rawLogView->clear();
    if (!detailMessage.isEmpty()) m_rawLogView->appendPlainText(detailMessage);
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
  if (m_statusLabel) m_statusLabel->setText(statusText);
  emit diagnosticsUpdated(m_allDiagnostics);
}

bool BuildDiagnosticsDockWidget::reconfigureProject(const QString& targetPath) {
  const QString wsRoot = !m_workspaceRoot.isEmpty() ? m_workspaceRoot : QDir::currentPath();
  const QString probe = !targetPath.trimmed().isEmpty() ? targetPath.trimmed() : wsRoot;
  const auto kind = core::BuildProfileManager::detectBuildSystem(probe, wsRoot);
  const QString projRoot = core::BuildProfileManager::resolveProjectRoot(probe, wsRoot);
  if (kind != core::BuildToolKind::Meson && kind != core::BuildToolKind::CMake) {
    showStatusDiagnostic(
        tr("Reconfigure Unavailable (no Meson or CMake project)"),
        tr("No meson.build or CMakeLists.txt found in %1. Reconfigure Build Directory requires a Meson or CMake workspace.")
            .arg(projRoot),
        projRoot);
    return false;
  }
  const auto prof = core::BuildProfileManager::profileFromString(selectedProfile());
  const bool alreadyConfigured =
      core::BuildProfileManager::isBuildDirectoryConfigured(kind, projRoot, m_configuredBuildDir);
  const core::BuildCommandSpec spec =
      alreadyConfigured
          ? core::BuildProfileManager::reconfigureCommand(kind, projRoot, prof, m_configuredBuildDir, true)
          : core::BuildProfileManager::configureCommand(kind, projRoot, prof, m_configuredBuildDir, false);
  if (spec.program.isEmpty() && spec.shellCommand.isEmpty()) return false;
  if (m_rawLogToggleBtn && !m_rawLogToggleBtn->isChecked()) {
    m_rawLogToggleBtn->setChecked(true);
  }
  const QString sysName = core::BuildProfileManager::buildSystemName(kind);
  const QString label = alreadyConfigured ? tr("RECONFIGURING [%1]").arg(sysName)
                                          : tr("CONFIGURING [%1]").arg(sysName);
  startBuildCommand(spec, label);
  return true;
}

void BuildDiagnosticsDockWidget::clearDiagnostics() {
  m_parser.clear();
  m_allDiagnostics.clear();
  m_errorCount = 0;
  m_warningCount = 0;
  if (m_table) m_table->setRowCount(0);
  if (m_rawLogView) m_rawLogView->clear();
  updateSummaryCounts();
  emit diagnosticsUpdated({});
}

void BuildDiagnosticsDockWidget::startBuildCommand(const core::BuildCommandSpec& spec, const QString& statusLabel) {
  if (isBuildRunning()) cancelBuild();

  m_activeSpec = spec;
  m_buildSettled = false;
  m_parser.clear();
  m_parser.setBaseDirectory(spec.workingDirectory);
  m_allDiagnostics.clear();
  m_errorCount = 0;
  m_warningCount = 0;
  if (m_table) m_table->setRowCount(0);
  if (m_rawLogView) {
    m_rawLogView->clear();
    if (!spec.shellCommand.isEmpty()) m_rawLogView->appendPlainText(QStringLiteral("$ %1").arg(spec.shellCommand));
  }
  updateSummaryCounts();

  auto* proc = new QProcess(this);
  m_process = proc;
  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert(QStringLiteral("PATH"),
             QStringLiteral("/usr/lib64/openmpi/bin:/usr/lib/openmpi/bin:/usr/lib64/mpich/bin:/usr/lib/mpich/bin:/usr/bin:/usr/local/bin:") +
                 env.value(QStringLiteral("PATH")));
  proc->setProcessEnvironment(env);
  proc->setProcessChannelMode(QProcess::MergedChannels);
  if (!spec.workingDirectory.isEmpty()) proc->setWorkingDirectory(spec.workingDirectory);

  connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
    if (proc) handleProcessOutput(QString::fromUtf8(proc->readAllStandardOutput()));
  });
  connect(proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
    if (err == QProcess::FailedToStart) finishBuild(-1, QProcess::CrashExit, true);
  });
  connect(proc, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this](int code, QProcess::ExitStatus status) { finishBuild(code, status, false); });

  updateRunningUiState(true);
  const QString lbl = statusLabel.isEmpty() ? tr("Building...") : statusLabel;
  if (m_statusLabel) m_statusLabel->setText(lbl);
  emit buildStarted(lbl);

  if (spec.program.isEmpty() && !spec.shellCommand.isEmpty()) {
    proc->start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), spec.shellCommand});
  } else {
    proc->start(spec.program, spec.arguments);
  }
}

void BuildDiagnosticsDockWidget::cancelBuild() {
  if (m_process && m_process->state() != QProcess::NotRunning) {
    m_process->kill();
    if (m_statusLabel) m_statusLabel->setText(tr("Cancelled"));
  }
}

void BuildDiagnosticsDockWidget::handleProcessOutput(const QString& chunk) {
  if (chunk.isEmpty()) return;
  if (m_rawLogView) m_rawLogView->appendPlainText(chunk.trimmed());
  const int prevCount = m_allDiagnostics.size();
  m_parser.feedChunk(chunk);
  m_allDiagnostics = m_parser.diagnostics();
  if (m_allDiagnostics.size() != prevCount) {
    updateSummaryCounts();
    applyFilter();
    emit diagnosticsUpdated(m_allDiagnostics);
  }
}

void BuildDiagnosticsDockWidget::finishBuild(int exitCode, QProcess::ExitStatus exitStatus, bool failedToStart) {
  if (m_buildSettled) return;
  m_buildSettled = true;
  if (m_process) {
    const QString tail = QString::fromUtf8(m_process->readAllStandardOutput());
    if (!tail.isEmpty()) handleProcessOutput(tail);
    m_parser.feedChunk(QStringLiteral("\n"));
    m_allDiagnostics = m_parser.diagnostics();
    m_process->deleteLater();
    m_process.clear();
  }
  updateRunningUiState(false);
  updateSummaryCounts();
  applyFilter();
  emit diagnosticsUpdated(m_allDiagnostics);

  const bool ok = (!failedToStart && exitStatus == QProcess::NormalExit && exitCode == 0);
  if (m_statusLabel) {
    m_statusLabel->setText(ok ? tr("Build Succeeded") : tr("Build Failed (exit %1)").arg(exitCode));
  }
  emit buildFinished(ok, exitCode, m_activeSpec);
}

void BuildDiagnosticsDockWidget::updateRunningUiState(bool running) {
  if (m_buildBtn) m_buildBtn->setEnabled(!running);
  if (m_rebuildBtn) m_rebuildBtn->setEnabled(!running);
  if (m_reconfigureBtn) m_reconfigureBtn->setEnabled(!running);
  if (m_cleanBtn) m_cleanBtn->setEnabled(!running);
  if (m_cancelBtn) m_cancelBtn->setEnabled(running);
}

void BuildDiagnosticsDockWidget::updateSummaryCounts() {
  int errs = 0;
  int warns = 0;
  for (const auto& d : m_allDiagnostics) {
    if (d.severity == core::DiagnosticSeverity::Error) ++errs;
    else if (d.severity == core::DiagnosticSeverity::Warning) ++warns;
  }
  m_errorCount = errs;
  m_warningCount = warns;
  if (m_errFilterBtn) m_errFilterBtn->setText(tr("Errors (%1)").arg(errs));
  if (m_warnFilterBtn) m_warnFilterBtn->setText(tr("Warnings (%1)").arg(warns));
}

void BuildDiagnosticsDockWidget::applyFilter() {
  if (!m_table) return;
  const QString needle = m_textFilterEdit ? m_textFilterEdit->text().trimmed() : QString();
  m_table->setRowCount(0);
  for (const auto& d : m_allDiagnostics) {
    if (m_severityFilter == SeverityFilter::ErrorsOnly && d.severity != core::DiagnosticSeverity::Error) continue;
    if (m_severityFilter == SeverityFilter::WarningsOnly && d.severity != core::DiagnosticSeverity::Warning) continue;
    if (!needle.isEmpty() && !d.filePath.contains(needle, Qt::CaseInsensitive) &&
        !d.message.contains(needle, Qt::CaseInsensitive)) {
      continue;
    }
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    const QString sevText = (d.severity == core::DiagnosticSeverity::Error)
                                ? tr("Error")
                                : (d.severity == core::DiagnosticSeverity::Warning ? tr("Warning") : tr("Note"));
    auto* sevItem = new QTableWidgetItem(sevText);
    auto* fileItem = new QTableWidgetItem(QFileInfo(d.filePath).fileName().isEmpty() ? d.filePath : QFileInfo(d.filePath).fileName());
    fileItem->setData(Qt::UserRole, d.filePath);
    fileItem->setToolTip(d.filePath);
    auto* lineItem = new QTableWidgetItem(QString::number(d.line));
    lineItem->setData(Qt::UserRole, std::max(0, d.column - 1));
    auto* msgItem = new QTableWidgetItem(d.message);
    m_table->setItem(row, 0, sevItem);
    m_table->setItem(row, 1, fileItem);
    m_table->setItem(row, 2, lineItem);
    m_table->setItem(row, 3, msgItem);
  }
}

void BuildDiagnosticsDockWidget::reloadStyle() {
  const auto pal = core::ThemeManager::activePalette();
  const QString uiStack = core::ThemeManager::uiFontCssStack();
  const QString codeStack = core::ThemeManager::codeFontCssStack();
  const QString uiPtStr = QString::number(core::ThemeManager::uiFont().pointSizeF(), 'g', 4);
  const QString codePtStr = QString::number(core::ThemeManager::codeFont().pointSizeF(), 'g', 4);
  setStyleSheet(QStringLiteral(
                    "QWidget#BuildDiagnosticsDock { background: %1; color: %2; font-family: %5; font-size: %7pt; }"
                    " QTableWidget#buildDiagnosticsTable { background: %1; color: %2; border: 1px solid %3; gridline-color: %3; font-family: %5; font-size: %7pt; }"
                    " QHeaderView::section { background: %4; color: %2; border: 1px solid %3; padding: 3px 6px; font-family: %5; font-size: %7pt; font-weight: 600; }"
                    " QPlainTextEdit#buildRawLogView { background: %1; color: %2; border: 1px solid %3; font-family: %6; font-size: %8pt; }")
                    .arg(pal.canvasHex, pal.textHex, pal.borderHex, pal.headerHex, uiStack, codeStack, uiPtStr, codePtStr));
}

}  // namespace gridlock::ui
