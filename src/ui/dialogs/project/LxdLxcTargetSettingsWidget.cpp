/**
 * @file LxdLxcTargetSettingsWidget.cpp
 * @brief Implementation of LXD / LXC execution target settings widget for `LaunchConfigDialog`.
 */

#include "LxdLxcTargetSettingsWidget.hpp"

#include "../../../core/execution/LxdLxcExecutionTarget.hpp"
#include "../../../core/process/TrustedProcessRunner.hpp"
#include "ProjectDialogStyle.hpp"

#include <algorithm>

#include <QCheckBox>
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

LxdLxcTargetSettingsWidget::LxdLxcTargetSettingsWidget(QWidget* parent)
    : ExecutionTargetSettingsWidget(parent) {
  setObjectName(QStringLiteral("LxdLxcTargetSettingsWidget"));
  auto* form = new QFormLayout(this);
  form->setContentsMargins(0, 4, 0, 0);
  form->setSpacing(6);

  auto* modeRow = new QHBoxLayout();
  modeRow->setSpacing(6);
  m_modeCombo = new QComboBox(this);
  m_modeCombo->setObjectName(QStringLiteral("lxdTargetModeCombo"));
  m_modeCombo->setAccessibleName(tr("LXD or LXC execution mode"));
  m_modeCombo->addItem(tr("LXD (lxc exec)"), QStringLiteral("lxd"));
  m_modeCombo->addItem(tr("LXC (lxc-attach)"), QStringLiteral("lxc"));

  m_availBadge = new QLabel(tr("Not probed"), this);
  m_availBadge->setObjectName(QStringLiteral("lxdTargetAvailBadge"));
  m_probeBtn = new QPushButton(tr("Probe"), this);
  m_probeBtn->setObjectName(QStringLiteral("lxdTargetProbeBtn"));
  m_probeBtn->setAccessibleName(tr("Probe LXD or LXC availability"));
  m_probeBtn->setEnabled(false);

  m_cancelProbeBtn = new QPushButton(tr("Cancel"), this);
  m_cancelProbeBtn->setObjectName(QStringLiteral("lxdTargetCancelProbeBtn"));
  m_cancelProbeBtn->setAccessibleName(tr("Cancel LXD or LXC probe"));
  m_cancelProbeBtn->setVisible(false);

  modeRow->addWidget(m_modeCombo, 1);
  modeRow->addWidget(m_availBadge);
  modeRow->addWidget(m_probeBtn);
  modeRow->addWidget(m_cancelProbeBtn);
  form->addRow(tr("Mode:"), modeRow);

  auto* instBox = new QWidget(this);
  auto* instVBox = new QVBoxLayout(instBox);
  instVBox->setContentsMargins(0, 0, 0, 0);
  instVBox->setSpacing(2);
  m_instanceEdit = new QLineEdit(instBox);
  m_instanceEdit->setObjectName(QStringLiteral("lxdTargetInstanceEdit"));
  m_instanceEdit->setAccessibleName(tr("Container or instance name"));
  m_instanceEdit->setPlaceholderText(tr("Required container / instance name (e.g., hpc-dev-01)"));
  m_instanceHintLabel = createInlineValidationHintLabel(
      QStringLiteral("lxdTargetInstanceValidationHint"), instBox);
  instVBox->addWidget(m_instanceEdit);
  instVBox->addWidget(m_instanceHintLabel);
  form->addRow(tr("Instance Name:"), instBox);

  m_lxdScopeRowWidget = new QWidget(this);
  auto* scopeLay = new QHBoxLayout(m_lxdScopeRowWidget);
  scopeLay->setContentsMargins(0, 0, 0, 0);
  scopeLay->setSpacing(6);
  m_remoteEdit = new QLineEdit(m_lxdScopeRowWidget);
  m_remoteEdit->setObjectName(QStringLiteral("lxdTargetRemoteEdit"));
  m_remoteEdit->setAccessibleName(tr("LXD Remote Name"));
  m_remoteEdit->setPlaceholderText(tr("local"));
  m_projectEdit = new QLineEdit(m_lxdScopeRowWidget);
  m_projectEdit->setObjectName(QStringLiteral("lxdTargetProjectEdit"));
  m_projectEdit->setAccessibleName(tr("LXD Project Name"));
  m_projectEdit->setPlaceholderText(tr("default"));
  scopeLay->addWidget(new QLabel(tr("Remote:"), m_lxdScopeRowWidget));
  scopeLay->addWidget(m_remoteEdit, 1);
  scopeLay->addWidget(new QLabel(tr("Project:"), m_lxdScopeRowWidget));
  scopeLay->addWidget(m_projectEdit, 1);
  form->addRow(tr("LXD Scope:"), m_lxdScopeRowWidget);

  auto* pathRow = new QHBoxLayout();
  pathRow->setSpacing(6);
  m_workDirEdit = new QLineEdit(this);
  m_workDirEdit->setObjectName(QStringLiteral("lxdTargetWorkDirEdit"));
  m_workDirEdit->setAccessibleName(tr("LXD Container Working Directory"));
  m_workDirEdit->setPlaceholderText(tr("/root"));
  m_remoteBinaryEdit = new QLineEdit(this);
  m_remoteBinaryEdit->setObjectName(QStringLiteral("lxdTargetRemoteBinaryEdit"));
  m_remoteBinaryEdit->setAccessibleName(tr("LXD Container Binary Path"));
  m_remoteBinaryEdit->setPlaceholderText(tr("/root/app"));
  pathRow->addWidget(m_workDirEdit, 1);
  pathRow->addWidget(new QLabel(tr("Binary:"), this));
  pathRow->addWidget(m_remoteBinaryEdit, 1);
  form->addRow(tr("Container WorkDir:"), pathRow);

  m_pushBinaryCheck = new QCheckBox(tr("Push binary before launch (lxc file push)"), this);
  m_pushBinaryCheck->setObjectName(QStringLiteral("lxdTargetPushBinaryCheck"));
  m_pushBinaryCheck->setAccessibleName(tr("Push Binary Before Launch"));
  form->addRow(QString(), m_pushBinaryCheck);

  auto* ufRow = new QHBoxLayout();
  ufRow->setSpacing(6);
  m_userEdit = new QLineEdit(this);
  m_userEdit->setObjectName(QStringLiteral("lxdTargetUserEdit"));
  m_userEdit->setAccessibleName(tr("LXD User or UID"));
  m_userEdit->setPlaceholderText(tr("UID/GID or user (optional)"));
  m_extraFlagsEdit = new QLineEdit(this);
  m_extraFlagsEdit->setObjectName(QStringLiteral("lxdTargetExtraFlagsEdit"));
  m_extraFlagsEdit->setAccessibleName(tr("LXD Extra Flags"));
  m_extraFlagsEdit->setPlaceholderText(tr("Extra argv flags"));
  ufRow->addWidget(m_userEdit, 1);
  ufRow->addWidget(m_extraFlagsEdit, 2);
  form->addRow(tr("User / Extra Flags:"), ufRow);

  auto* dbgRow = new QHBoxLayout();
  dbgRow->setSpacing(6);
  m_debugModeCombo = new QComboBox(this);
  m_debugModeCombo->setObjectName(QStringLiteral("lxdTargetDebugModeCombo"));
  m_debugModeCombo->setAccessibleName(tr("LXD Debug Server Mode"));
  m_debugModeCombo->addItem(tr("Launch gdbserver"), QStringLiteral("gdbserver"));
  m_debugModeCombo->addItem(tr("Launch lldb-server"), QStringLiteral("lldb-server"));
  m_debugModeCombo->addItem(tr("Run directly"), QStringLiteral("direct"));
  m_debugPortSpin = new QSpinBox(this);
  m_debugPortSpin->setObjectName(QStringLiteral("lxdTargetDebugPortSpin"));
  m_debugPortSpin->setAccessibleName(tr("LXD Debug Server Port"));
  m_debugPortSpin->setRange(1, 65535);
  m_debugPortSpin->setValue(2345);
  dbgRow->addWidget(m_debugModeCombo, 1);
  dbgRow->addWidget(new QLabel(tr("Port:"), this));
  dbgRow->addWidget(m_debugPortSpin);
  form->addRow(tr("Debug Mode:"), dbgRow);

  connect(m_probeBtn, &QPushButton::clicked, this, &LxdLxcTargetSettingsWidget::onProbeLxdLxc);
  connect(m_cancelProbeBtn, &QPushButton::clicked, this, [this]() { cancelActiveProbe(true); });
  connect(m_modeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
    if (!m_loading && m_activeProbeHandle) cancelActiveProbe(false);
    updateModeVisibility();
    if (!m_loading) {
      emit settingsChanged();
      emit beforeLaunchHintChanged();
    }
  });
  connect(m_instanceEdit, &QLineEdit::textChanged, this, [this]() { updateValidationHints(); });
  connect(m_pushBinaryCheck, &QCheckBox::toggled, this, [this](bool) {
    if (!m_loading) {
      emit settingsChanged();
      emit beforeLaunchHintChanged();
    }
  });
  updateModeVisibility();
  updateValidationHints();
}

LxdLxcTargetSettingsWidget::~LxdLxcTargetSettingsWidget() {
  cancelActiveProbe(false);
}

void LxdLxcTargetSettingsWidget::setWorkspaceTrusted(bool trusted) {
  ExecutionTargetSettingsWidget::setWorkspaceTrusted(trusted);
  if (m_probeBtn) {
    m_probeBtn->setEnabled(trusted && !m_activeProbeHandle);
    m_probeBtn->setToolTip(trusted ? tr("Check whether lxc or lxc-attach is installed")
                                   : tr("Trust this workspace to probe LXD/LXC"));
  }
}

void LxdLxcTargetSettingsWidget::updateModeVisibility() {
  const bool isLxd = (m_modeCombo->currentData().toString() != QLatin1String("lxc"));
  if (m_lxdScopeRowWidget) m_lxdScopeRowWidget->setVisible(isLxd);
  if (m_pushBinaryCheck) m_pushBinaryCheck->setVisible(isLxd);
}

void LxdLxcTargetSettingsWidget::updateValidationHints() {
  const QString inst = m_instanceEdit ? m_instanceEdit->text().trimmed() : QString();
  if (inst.isEmpty()) {
    updateInlineValidationHint(m_instanceHintLabel,
                               tr("Required: LXD/LXC container instance name."));
  } else {
    updateInlineValidationHint(m_instanceHintLabel, QString());
  }
}

void LxdLxcTargetSettingsWidget::cancelActiveProbe(bool reportCanceled) {
  ++m_probeGeneration;
  if (m_activeProbeHandle) {
    auto handle = std::move(m_activeProbeHandle);
    handle->cancel();
  }
  if (m_cancelProbeBtn) m_cancelProbeBtn->setVisible(false);
  if (m_probeBtn) m_probeBtn->setEnabled(m_workspaceTrusted);
  if (reportCanceled) {
    if (m_availBadge) {
      m_availBadge->setText(tr("Canceled"));
      m_availBadge->setToolTip(tr("LXD/LXC probe canceled."));
    }
    emit statusMessageChanged(tr("LXD/LXC probe canceled."), false);
  }
}

void LxdLxcTargetSettingsWidget::onProbeLxdLxc() {
  if (!m_workspaceTrusted) {
    emit statusMessageChanged(tr("Trust this workspace before probing LXD/LXC."), true);
    return;
  }
  cancelActiveProbe(false);

  const bool isLxc =
      m_modeCombo && (m_modeCombo->currentData().toString().trimmed().toLower() == QLatin1String("lxc"));
  const QStringList candidates = isLxc ? QStringList{QStringLiteral("lxc-attach")}
                                       : QStringList{QStringLiteral("lxc"), QStringLiteral("lxc-attach")};

  if (m_probeBtn) m_probeBtn->setEnabled(false);
  if (m_cancelProbeBtn) m_cancelProbeBtn->setVisible(true);
  if (m_availBadge) {
    m_availBadge->setText(tr("Probing..."));
    m_availBadge->setToolTip(tr("Probing LXD/LXC availability..."));
  }

  const uint64_t gen = ++m_probeGeneration;
  probeNextCandidate(candidates, 0, gen);
}

void LxdLxcTargetSettingsWidget::probeNextCandidate(const QStringList& candidates,
                                                    int index,
                                                    uint64_t gen) {
  if (gen != m_probeGeneration || index < 0 || index >= candidates.size()) return;

  const QString tool = candidates.at(index);
  core::process::ProcessRequest req;
  req.program = tool;
  req.args = {QStringLiteral("--version")};
  req.workspaceRoot = m_workspaceRoot;
  req.trustPolicy = core::process::ProcessTrustPolicy::WorkspaceTrustedRequired;
  req.timeoutMs = 3000;

  core::process::IProcessRunner& runner =
      m_processRunner ? *m_processRunner : core::process::TrustedProcessRunner::sharedDefault();
  const QPointer<LxdLxcTargetSettingsWidget> guard(this);
  m_activeProbeHandle = runner.runAsync(
      req, [guard, candidates, index, gen, tool](core::process::ProcessResult res) {
        if (!guard || guard->m_probeGeneration != gen) return;

        if (res.canceled) {
          guard->m_activeProbeHandle.reset();
          if (guard->m_cancelProbeBtn) guard->m_cancelProbeBtn->setVisible(false);
          if (guard->m_probeBtn) guard->m_probeBtn->setEnabled(guard->m_workspaceTrusted);
          return;
        }
        if (res.trustBlocked) {
          guard->m_activeProbeHandle.reset();
          if (guard->m_cancelProbeBtn) guard->m_cancelProbeBtn->setVisible(false);
          if (guard->m_probeBtn) guard->m_probeBtn->setEnabled(guard->m_workspaceTrusted);
          const QString msg = res.errorString.trimmed().isEmpty()
                                  ? tr("Workspace is untrusted; trust workspace to probe LXD/LXC.")
                                  : res.errorString.trimmed();
          if (guard->m_availBadge) {
            guard->m_availBadge->setText(tr("Untrusted"));
            guard->m_availBadge->setToolTip(msg);
          }
          emit guard->statusMessageChanged(msg, true);
          return;
        }
        if (res.succeeded()) {
          guard->m_activeProbeHandle.reset();
          if (guard->m_cancelProbeBtn) guard->m_cancelProbeBtn->setVisible(false);
          if (guard->m_probeBtn) guard->m_probeBtn->setEnabled(guard->m_workspaceTrusted);
          const QString firstLine =
              QString::fromUtf8(res.stdoutBytes).trimmed().section(QLatin1Char('\n'), 0, 0);
          const QString detail = firstLine.isEmpty() ? tr("%1 available").arg(tool) : firstLine;
          if (guard->m_availBadge) {
            guard->m_availBadge->setText(tr("Ready (%1)").arg(tool));
            guard->m_availBadge->setToolTip(detail);
          }
          emit guard->statusMessageChanged(detail, false);
          return;
        }
        if (index + 1 < candidates.size()) {
          guard->probeNextCandidate(candidates, index + 1, gen);
          return;
        }

        guard->m_activeProbeHandle.reset();
        if (guard->m_cancelProbeBtn) guard->m_cancelProbeBtn->setVisible(false);
        if (guard->m_probeBtn) guard->m_probeBtn->setEnabled(guard->m_workspaceTrusted);
        const QString msg = tr("Neither lxc (LXD) nor lxc-attach (LXC) was found on PATH.");
        if (guard->m_availBadge) {
          guard->m_availBadge->setText(tr("Unavailable"));
          guard->m_availBadge->setToolTip(msg);
        }
        emit guard->statusMessageChanged(msg, true);
      });
}

void LxdLxcTargetSettingsWidget::loadFromConfig(const core::LaunchConfiguration& cfg) {
  m_loading = true;
  const auto& s = cfg.executionTarget.lxdLxc;
  const QSignalBlocker b1(m_modeCombo);
  const QSignalBlocker b2(m_pushBinaryCheck);
  const int mIdx = m_modeCombo->findData(s.mode.trimmed().toLower());
  m_modeCombo->setCurrentIndex(mIdx >= 0 ? mIdx : 0);
  m_instanceEdit->setText(s.instanceName);
  m_remoteEdit->setText(s.remoteName.isEmpty() ? QStringLiteral("local") : s.remoteName);
  m_projectEdit->setText(s.projectName.isEmpty() ? QStringLiteral("default") : s.projectName);
  m_workDirEdit->setText(s.containerWorkDir.isEmpty() ? QStringLiteral("/root") : s.containerWorkDir);
  m_remoteBinaryEdit->setText(s.remoteBinaryPath);
  m_pushBinaryCheck->setChecked(s.pushBinaryBeforeLaunch);
  m_userEdit->setText(s.userSpec);
  m_extraFlagsEdit->setText(s.extraFlags);
  const int dIdx = m_debugModeCombo->findData(s.debugMode.trimmed().toLower());
  m_debugModeCombo->setCurrentIndex(dIdx >= 0 ? dIdx : 0);
  m_debugPortSpin->setValue(std::clamp(s.debugPort, 1, 65535));
  updateModeVisibility();
  updateValidationHints();
  m_loading = false;
}

void LxdLxcTargetSettingsWidget::applyToConfig(core::LaunchConfiguration& cfg) const {
  auto& s = cfg.executionTarget.lxdLxc;
  s.mode = m_modeCombo->currentData().toString();
  s.instanceName = m_instanceEdit->text().trimmed();
  s.remoteName = m_remoteEdit->text().trimmed();
  s.projectName = m_projectEdit->text().trimmed();
  s.containerWorkDir = m_workDirEdit->text().trimmed();
  s.remoteBinaryPath = m_remoteBinaryEdit->text().trimmed();
  s.pushBinaryBeforeLaunch = m_pushBinaryCheck->isChecked();
  s.userSpec = m_userEdit->text().trimmed();
  s.extraFlags = m_extraFlagsEdit->text().trimmed();
  s.debugMode = m_debugModeCombo->currentData().toString();
  s.debugPort = m_debugPortSpin->value();
}

}  // namespace gridlock::ui
