/**
 * @file RemoteTargetSettingsWidget.cpp
 * @brief Implementation of Remote SSH / gdbserver settings widget with trust-gated Test Connection.
 */

#include "RemoteTargetSettingsWidget.hpp"

#include "../../../core/execution/RemoteExecutionTarget.hpp"
#include "../../../core/process/TrustedProcessRunner.hpp"
#include "../../utils/FileDialogHelper.hpp"
#include "ProjectDialogStyle.hpp"

#include <algorithm>

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

namespace gridlock::ui {

RemoteTargetSettingsWidget::RemoteTargetSettingsWidget(QWidget* parent)
    : ExecutionTargetSettingsWidget(parent) {
  setObjectName(QStringLiteral("RemoteTargetSettingsWidget"));
  auto* form = new QFormLayout(this);
  form->setContentsMargins(0, 4, 0, 0);
  form->setSpacing(6);

  // Host + Port + User + inline validation hint
  auto* hostBox = new QWidget(this);
  auto* hostVBox = new QVBoxLayout(hostBox);
  hostVBox->setContentsMargins(0, 0, 0, 0);
  hostVBox->setSpacing(2);
  auto* hostRow = new QHBoxLayout();
  hostRow->setSpacing(6);
  m_hostEdit = new QLineEdit(hostBox);
  m_hostEdit->setObjectName(QStringLiteral("remoteTargetHostEdit"));
  m_hostEdit->setAccessibleName(tr("Remote SSH host"));
  m_hostEdit->setPlaceholderText(tr("host.example.org"));
  m_sshPortSpin = new QSpinBox(hostBox);
  m_sshPortSpin->setObjectName(QStringLiteral("remoteTargetSshPortSpin"));
  m_sshPortSpin->setAccessibleName(tr("SSH Port"));
  m_sshPortSpin->setRange(1, 65535);
  m_sshPortSpin->setValue(22);
  m_userEdit = new QLineEdit(hostBox);
  m_userEdit->setObjectName(QStringLiteral("remoteTargetUserEdit"));
  m_userEdit->setAccessibleName(tr("Remote SSH User"));
  m_userEdit->setPlaceholderText(tr("user (optional)"));
  hostRow->addWidget(m_hostEdit, 2);
  hostRow->addWidget(new QLabel(tr("Port:"), hostBox));
  hostRow->addWidget(m_sshPortSpin);
  hostRow->addWidget(new QLabel(tr("User:"), hostBox));
  hostRow->addWidget(m_userEdit, 1);
  m_hostHintLabel = createInlineValidationHintLabel(
      QStringLiteral("remoteTargetHostValidationHint"), hostBox);
  hostVBox->addLayout(hostRow);
  hostVBox->addWidget(m_hostHintLabel);
  form->addRow(tr("Host / SSH:"), hostBox);

  // Auth method + identity file (never plaintext passwords)
  m_authCombo = new QComboBox(this);
  m_authCombo->setObjectName(QStringLiteral("remoteTargetAuthCombo"));
  m_authCombo->setAccessibleName(tr("SSH Authentication Method"));
  m_authCombo->addItem(tr("System SSH Agent / Default Keys"), QStringLiteral("ssh_agent"));
  m_authCombo->addItem(tr("SSH Identity File (Path)"), QStringLiteral("identity_file"));
  form->addRow(tr("Authentication:"), m_authCombo);

  m_identityRowWidget = new QWidget(this);
  auto* idLay = new QHBoxLayout(m_identityRowWidget);
  idLay->setContentsMargins(0, 0, 0, 0);
  idLay->setSpacing(6);
  m_identityFileEdit = new QLineEdit(m_identityRowWidget);
  m_identityFileEdit->setObjectName(QStringLiteral("remoteTargetIdentityFileEdit"));
  m_identityFileEdit->setAccessibleName(tr("SSH Identity File Path"));
  m_identityFileEdit->setPlaceholderText(tr("~/.ssh/id_ed25519"));
  m_identityBrowseBtn = new QPushButton(tr("Browse..."), m_identityRowWidget);
  m_identityBrowseBtn->setObjectName(QStringLiteral("remoteTargetIdentityBrowseBtn"));
  m_identityBrowseBtn->setAccessibleName(tr("Browse SSH Identity File"));
  idLay->addWidget(m_identityFileEdit, 1);
  idLay->addWidget(m_identityBrowseBtn);
  form->addRow(tr("Identity File:"), m_identityRowWidget);

  // Remote workdir + binary
  auto* pathRow = new QHBoxLayout();
  pathRow->setSpacing(6);
  m_remoteWorkDirEdit = new QLineEdit(this);
  m_remoteWorkDirEdit->setObjectName(QStringLiteral("remoteTargetWorkDirEdit"));
  m_remoteWorkDirEdit->setAccessibleName(tr("Remote Working Directory"));
  m_remoteWorkDirEdit->setPlaceholderText(tr("/scratch/user/run"));
  m_remoteBinaryEdit = new QLineEdit(this);
  m_remoteBinaryEdit->setObjectName(QStringLiteral("remoteTargetRemoteBinaryEdit"));
  m_remoteBinaryEdit->setAccessibleName(tr("Remote Binary Path"));
  m_remoteBinaryEdit->setPlaceholderText(tr("/scratch/user/run/app"));
  pathRow->addWidget(m_remoteWorkDirEdit, 1);
  pathRow->addWidget(new QLabel(tr("Binary:"), this));
  pathRow->addWidget(m_remoteBinaryEdit, 1);
  form->addRow(tr("Remote WorkDir:"), pathRow);

  // Deploy + Debug Mode + Port
  auto* depDbgRow = new QHBoxLayout();
  depDbgRow->setSpacing(6);
  m_deployCombo = new QComboBox(this);
  m_deployCombo->setObjectName(QStringLiteral("remoteTargetDeployCombo"));
  m_deployCombo->setAccessibleName(tr("Remote Deploy Method"));
  m_deployCombo->addItem(tr("No Deploy"), QStringLiteral("none"));
  m_deployCombo->addItem(tr("Copy via SCP"), QStringLiteral("scp"));
  m_deployCombo->addItem(tr("Sync via rsync"), QStringLiteral("rsync"));

  m_debugModeCombo = new QComboBox(this);
  m_debugModeCombo->setObjectName(QStringLiteral("remoteTargetDebugModeCombo"));
  m_debugModeCombo->setAccessibleName(tr("Remote Debug Server Mode"));
  m_debugModeCombo->addItem(tr("Launch gdbserver"), QStringLiteral("gdbserver"));
  m_debugModeCombo->addItem(tr("Connect to running gdbserver"), QStringLiteral("connect_gdbserver"));
  m_debugModeCombo->addItem(tr("Launch lldb-server"), QStringLiteral("lldb-server"));

  m_debugPortSpin = new QSpinBox(this);
  m_debugPortSpin->setObjectName(QStringLiteral("remoteTargetDebugPortSpin"));
  m_debugPortSpin->setAccessibleName(tr("Remote Debug Server Port"));
  m_debugPortSpin->setRange(1, 65535);
  m_debugPortSpin->setValue(2345);
  depDbgRow->addWidget(m_deployCombo);
  depDbgRow->addWidget(m_debugModeCombo, 1);
  depDbgRow->addWidget(m_debugPortSpin);
  form->addRow(tr("Deploy / Debug:"), depDbgRow);

  // Trust-gated Test Connection row
  auto* testRow = new QHBoxLayout();
  testRow->setSpacing(6);
  m_testConnBtn = new QPushButton(tr("Test Connection"), this);
  m_testConnBtn->setObjectName(QStringLiteral("remoteTargetTestConnBtn"));
  m_testConnBtn->setAccessibleName(tr("Test SSH connection to remote target"));
  m_testConnBtn->setEnabled(false);
  m_cancelTestBtn = new QPushButton(tr("Cancel"), this);
  m_cancelTestBtn->setObjectName(QStringLiteral("remoteTargetCancelTestBtn"));
  m_cancelTestBtn->setAccessibleName(tr("Cancel SSH Connection Test"));
  m_cancelTestBtn->setVisible(false);
  m_connStatusLabel = new QLabel(tr("Key/agent auth only (no passwords stored)"), this);
  m_connStatusLabel->setObjectName(QStringLiteral("remoteTargetConnStatusLabel"));
  testRow->addWidget(m_testConnBtn);
  testRow->addWidget(m_cancelTestBtn);
  testRow->addWidget(m_connStatusLabel, 1);
  form->addRow(QString(), testRow);

  connect(m_authCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
    updateAuthVisibility();
    if (!m_loading) emit settingsChanged();
  });
  connect(m_deployCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
    if (!m_loading) {
      emit settingsChanged();
      emit beforeLaunchHintChanged();
    }
  });
  connect(m_identityBrowseBtn, &QPushButton::clicked, this, [this]() {
    const QString picked = FileDialogHelper::getOpenFileName(this, tr("Select SSH Identity File"),
                                                             m_identityFileEdit->text().trimmed());
    if (!picked.isEmpty()) m_identityFileEdit->setText(picked);
  });
  connect(m_hostEdit, &QLineEdit::textChanged, this, [this]() { updateValidationHints(); });
  connect(m_sshPortSpin, QOverload<int>::of(&QSpinBox::valueChanged), this,
          [this](int) { updateValidationHints(); });
  connect(m_testConnBtn, &QPushButton::clicked, this, &RemoteTargetSettingsWidget::onTestConnection);
  connect(m_cancelTestBtn, &QPushButton::clicked, this, &RemoteTargetSettingsWidget::cancelActiveTest);
  updateAuthVisibility();
  updateValidationHints();
}

RemoteTargetSettingsWidget::~RemoteTargetSettingsWidget() {
  cancelActiveTest();
}

void RemoteTargetSettingsWidget::setWorkspaceTrusted(bool trusted) {
  ExecutionTargetSettingsWidget::setWorkspaceTrusted(trusted);
  if (m_testConnBtn) {
    m_testConnBtn->setEnabled(trusted && !m_activeTestHandle);
    m_testConnBtn->setToolTip(trusted ? tr("Run non-interactive SSH connectivity check")
                                      : tr("Trust this workspace before testing remote SSH connections"));
  }
}

void RemoteTargetSettingsWidget::updateAuthVisibility() {
  const bool useFile = (m_authCombo->currentData().toString() == QLatin1String("identity_file"));
  if (m_identityRowWidget) m_identityRowWidget->setVisible(useFile);
}

void RemoteTargetSettingsWidget::updateValidationHints() {
  const QString host = m_hostEdit ? m_hostEdit->text().trimmed() : QString();
  const int port = m_sshPortSpin ? m_sshPortSpin->value() : 22;
  if (host.isEmpty()) {
    updateInlineValidationHint(m_hostHintLabel,
                               tr("Required: remote SSH hostname or IP address."));
  } else if (port < 1 || port > 65535) {
    updateInlineValidationHint(m_hostHintLabel,
                               tr("Invalid SSH port: must be between 1 and 65535."));
  } else {
    updateInlineValidationHint(m_hostHintLabel, QString());
  }
}

void RemoteTargetSettingsWidget::cancelActiveTest() {
  if (m_activeTestHandle) {
    m_activeTestHandle->cancel();
    m_activeTestHandle.reset();
  }
  if (m_cancelTestBtn) m_cancelTestBtn->setVisible(false);
  if (m_testConnBtn) m_testConnBtn->setEnabled(m_workspaceTrusted);
}

void RemoteTargetSettingsWidget::onTestConnection() {
  if (!m_workspaceTrusted) {
    emit statusMessageChanged(tr("Trust this workspace before testing SSH connections."), true);
    return;
  }
  cancelActiveTest();

  core::LaunchConfiguration tmp;
  applyToConfig(tmp);
  core::execution::RemoteExecutionTarget provider;
  const auto cmd = provider.buildTestConnectionCommand(tmp.executionTarget.remote, m_workspaceRoot);
  if (!cmd.valid) {
    m_connStatusLabel->setText(cmd.errorMessage);
    emit statusMessageChanged(cmd.errorMessage, true);
    return;
  }

  core::process::ProcessRequest req;
  req.program = cmd.program;
  req.args = cmd.args;
  req.workingDir = cmd.workingDir;
  req.workspaceRoot = m_workspaceRoot;
  req.trustPolicy = core::process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.mergeStderrIntoStdout = true;
  req.timeoutMs = 8000;

  m_testConnBtn->setEnabled(false);
  m_cancelTestBtn->setVisible(true);
  m_connStatusLabel->setText(tr("Testing SSH connection..."));

  QPointer<RemoteTargetSettingsWidget> guard(this);
  core::process::IProcessRunner& runner =
      m_processRunner ? *m_processRunner : core::process::TrustedProcessRunner::sharedDefault();
  m_activeTestHandle = runner.runAsync(
      req, [guard](core::process::ProcessResult res) {
        if (!guard) return;
        guard->m_activeTestHandle.reset();
        guard->m_cancelTestBtn->setVisible(false);
        guard->m_testConnBtn->setEnabled(guard->m_workspaceTrusted);
        if (res.succeeded()) {
          guard->m_connStatusLabel->setText(tr("SSH connection succeeded."));
          emit guard->statusMessageChanged(tr("SSH connection verified."), false);
        } else {
          const QString msg = res.canceled
                                  ? tr("SSH connection test canceled.")
                                  : (!res.errorString.trimmed().isEmpty()
                                         ? res.errorString.trimmed()
                                         : QString::fromUtf8(res.stdoutBytes).trimmed());
          const QString display = msg.isEmpty() ? tr("SSH connection failed.") : msg.section(QLatin1Char('\n'), 0, 0);
          guard->m_connStatusLabel->setText(display);
          emit guard->statusMessageChanged(display, true);
        }
      });
}

void RemoteTargetSettingsWidget::loadFromConfig(const core::LaunchConfiguration& cfg) {
  m_loading = true;
  const auto& r = cfg.executionTarget.remote;
  const QSignalBlocker b1(m_authCombo);
  const QSignalBlocker b2(m_deployCombo);
  m_hostEdit->setText(r.host);
  m_sshPortSpin->setValue(std::clamp(r.sshPort, 1, 65535));
  m_userEdit->setText(r.user);
  m_remoteWorkDirEdit->setText(r.remoteWorkDir);
  const int aIdx = m_authCombo->findData(r.authMethod.trimmed().toLower());
  m_authCombo->setCurrentIndex(aIdx >= 0 ? aIdx : 0);
  m_identityFileEdit->setText(r.identityFile);
  m_remoteBinaryEdit->setText(r.remoteBinaryPath);
  const int depIdx = m_deployCombo->findData(r.deployMethod.trimmed().toLower());
  m_deployCombo->setCurrentIndex(depIdx >= 0 ? depIdx : 0);
  const int dbgIdx = m_debugModeCombo->findData(r.debugMode.trimmed().toLower());
  m_debugModeCombo->setCurrentIndex(dbgIdx >= 0 ? dbgIdx : 0);
  m_debugPortSpin->setValue(std::clamp(r.debugPort, 1, 65535));
  updateAuthVisibility();
  updateValidationHints();
  m_loading = false;
}

void RemoteTargetSettingsWidget::applyToConfig(core::LaunchConfiguration& cfg) const {
  auto& r = cfg.executionTarget.remote;
  r.host = m_hostEdit->text().trimmed();
  r.sshPort = m_sshPortSpin->value();
  r.user = m_userEdit->text().trimmed();
  r.remoteWorkDir = m_remoteWorkDirEdit->text().trimmed();
  r.authMethod = m_authCombo->currentData().toString();
  r.identityFile = m_identityFileEdit->text().trimmed();
  r.remoteBinaryPath = m_remoteBinaryEdit->text().trimmed();
  r.deployMethod = m_deployCombo->currentData().toString();
  r.debugMode = m_debugModeCombo->currentData().toString();
  r.debugPort = m_debugPortSpin->value();
}

}  // namespace gridlock::ui
