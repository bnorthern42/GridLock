/**
 * @file ContainerTargetSettingsWidget.cpp
 * @brief Implementation of Docker / Podman container settings widget for `LaunchConfigDialog`.
 */

#include "ContainerTargetSettingsWidget.hpp"

#include "../../../core/execution/ContainerExecutionTarget.hpp"
#include "../../../core/process/TrustedProcessRunner.hpp"
#include "ProjectDialogStyle.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

namespace gridlock::ui {

namespace {
constexpr int kColHost = 0;
constexpr int kColContainer = 1;
constexpr int kColRo = 2;
}  // namespace

ContainerTargetSettingsWidget::ContainerTargetSettingsWidget(QWidget* parent)
    : ExecutionTargetSettingsWidget(parent) {
  setObjectName(QStringLiteral("ContainerTargetSettingsWidget"));
  auto* form = new QFormLayout(this);
  form->setContentsMargins(0, 4, 0, 0);
  form->setSpacing(6);

  // Runtime + availability probe row
  auto* rtRow = new QHBoxLayout();
  rtRow->setSpacing(6);
  m_runtimeCombo = new QComboBox(this);
  m_runtimeCombo->setObjectName(QStringLiteral("containerTargetRuntimeCombo"));
  m_runtimeCombo->setAccessibleName(tr("Container runtime"));
  m_runtimeCombo->addItem(tr("Auto (Docker / Podman)"), QStringLiteral("auto"));
  m_runtimeCombo->addItem(tr("Docker"), QStringLiteral("docker"));
  m_runtimeCombo->addItem(tr("Podman"), QStringLiteral("podman"));

  m_availBadge = new QLabel(tr("Not probed"), this);
  m_availBadge->setObjectName(QStringLiteral("containerTargetAvailBadge"));
  m_probeBtn = new QPushButton(tr("Probe"), this);
  m_probeBtn->setObjectName(QStringLiteral("containerTargetProbeBtn"));
  m_probeBtn->setAccessibleName(tr("Probe container runtime availability"));
  m_probeBtn->setEnabled(false);

  m_cancelProbeBtn = new QPushButton(tr("Cancel"), this);
  m_cancelProbeBtn->setObjectName(QStringLiteral("containerTargetCancelProbeBtn"));
  m_cancelProbeBtn->setAccessibleName(tr("Cancel container runtime probe"));
  m_cancelProbeBtn->setVisible(false);

  rtRow->addWidget(m_runtimeCombo, 1);
  rtRow->addWidget(m_availBadge);
  rtRow->addWidget(m_probeBtn);
  rtRow->addWidget(m_cancelProbeBtn);
  form->addRow(tr("Runtime:"), rtRow);

  // Source mode + image tag + inline validation hint
  auto* srcBox = new QWidget(this);
  auto* srcVBox = new QVBoxLayout(srcBox);
  srcVBox->setContentsMargins(0, 0, 0, 0);
  srcVBox->setSpacing(2);
  auto* srcRow = new QHBoxLayout();
  srcRow->setSpacing(6);
  m_sourceModeCombo = new QComboBox(srcBox);
  m_sourceModeCombo->setObjectName(QStringLiteral("containerTargetSourceModeCombo"));
  m_sourceModeCombo->setAccessibleName(tr("Container image source mode"));
  m_sourceModeCombo->addItem(tr("Existing Image"), QStringLiteral("image"));
  m_sourceModeCombo->addItem(tr("Dockerfile"), QStringLiteral("dockerfile"));

  m_imageEdit = new QLineEdit(srcBox);
  m_imageEdit->setObjectName(QStringLiteral("containerTargetImageEdit"));
  m_imageEdit->setAccessibleName(tr("Container image tag"));
  m_imageEdit->setPlaceholderText(tr("e.g., ubuntu:24.04 or hpc-dev:latest"));
  srcRow->addWidget(m_sourceModeCombo);
  srcRow->addWidget(m_imageEdit, 1);
  m_imageHintLabel = createInlineValidationHintLabel(
      QStringLiteral("containerTargetImageValidationHint"), srcBox);
  srcVBox->addLayout(srcRow);
  srcVBox->addWidget(m_imageHintLabel);
  form->addRow(tr("Image / Source:"), srcBox);

  // Dockerfile options (shown only in dockerfile mode)
  m_dockerfileRowWidget = new QWidget(this);
  m_dockerfileRowWidget->setObjectName(QStringLiteral("containerTargetDockerfileBox"));
  auto* dfLay = new QHBoxLayout(m_dockerfileRowWidget);
  dfLay->setContentsMargins(0, 0, 0, 0);
  dfLay->setSpacing(6);
  m_dockerfileEdit = new QLineEdit(m_dockerfileRowWidget);
  m_dockerfileEdit->setObjectName(QStringLiteral("containerTargetDockerfileEdit"));
  m_dockerfileEdit->setAccessibleName(tr("Dockerfile Path"));
  m_dockerfileEdit->setPlaceholderText(tr("Dockerfile"));
  m_buildContextEdit = new QLineEdit(m_dockerfileRowWidget);
  m_buildContextEdit->setObjectName(QStringLiteral("containerTargetBuildContextEdit"));
  m_buildContextEdit->setAccessibleName(tr("Container Build Context"));
  m_buildContextEdit->setPlaceholderText(tr("Context (.)"));
  m_buildTargetEdit = new QLineEdit(m_dockerfileRowWidget);
  m_buildTargetEdit->setObjectName(QStringLiteral("containerTargetBuildTargetEdit"));
  m_buildTargetEdit->setAccessibleName(tr("Container Build Target Stage"));
  m_buildTargetEdit->setPlaceholderText(tr("Target stage (optional)"));
  dfLay->addWidget(m_dockerfileEdit, 2);
  dfLay->addWidget(m_buildContextEdit, 1);
  dfLay->addWidget(m_buildTargetEdit, 1);
  form->addRow(tr("Dockerfile / Context:"), m_dockerfileRowWidget);

  // Bind mounts table
  auto* mountBox = new QWidget(this);
  auto* mountLay = new QVBoxLayout(mountBox);
  mountLay->setContentsMargins(0, 0, 0, 0);
  mountLay->setSpacing(4);

  auto* mountBar = new QHBoxLayout();
  mountBar->setSpacing(4);
  m_addMountBtn = new QPushButton(tr("+ Mount"), mountBox);
  m_addMountBtn->setObjectName(QStringLiteral("containerTargetAddMountBtn"));
  m_addMountBtn->setAccessibleName(tr("Add Bind Mount"));
  m_mountWsBtn = new QPushButton(tr("Mount Workspace"), mountBox);
  m_mountWsBtn->setObjectName(QStringLiteral("containerTargetMountWorkspaceBtn"));
  m_mountWsBtn->setAccessibleName(tr("Add Workspace Bind Mount"));
  m_removeMountBtn = new QPushButton(tr("-"), mountBox);
  m_removeMountBtn->setObjectName(QStringLiteral("containerTargetRemoveMountBtn"));
  m_removeMountBtn->setAccessibleName(tr("Remove selected bind mount"));
  configureFontScaledCompactButton(m_removeMountBtn);
  mountBar->addWidget(m_addMountBtn);
  mountBar->addWidget(m_mountWsBtn);
  mountBar->addWidget(m_removeMountBtn);
  mountBar->addStretch(1);
  mountLay->addLayout(mountBar);

  m_mountsTable = new QTableWidget(0, 3, mountBox);
  m_mountsTable->setObjectName(QStringLiteral("containerTargetMountsTable"));
  m_mountsTable->setAccessibleName(tr("Bind Mounts Table"));
  m_mountsTable->setHorizontalHeaderLabels({tr("Host Path"), tr("Container Path"), tr("RO")});
  m_mountsTable->verticalHeader()->setVisible(false);
  m_mountsTable->horizontalHeader()->setSectionResizeMode(kColHost, QHeaderView::Stretch);
  m_mountsTable->horizontalHeader()->setSectionResizeMode(kColContainer, QHeaderView::Stretch);
  m_mountsTable->horizontalHeader()->setSectionResizeMode(kColRo, QHeaderView::ResizeToContents);
  m_mountsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_mountsTable->setMaximumHeight(96);
  mountLay->addWidget(m_mountsTable);
  form->addRow(tr("Bind Mounts:"), mountBox);

  // Ports + WorkDir + inline ports validation hint
  auto* pwBox = new QWidget(this);
  auto* pwVBox = new QVBoxLayout(pwBox);
  pwVBox->setContentsMargins(0, 0, 0, 0);
  pwVBox->setSpacing(2);
  auto* pwRow = new QHBoxLayout();
  pwRow->setSpacing(6);
  m_portsEdit = new QLineEdit(pwBox);
  m_portsEdit->setObjectName(QStringLiteral("containerTargetPortsEdit"));
  m_portsEdit->setAccessibleName(tr("Container Port Mappings"));
  m_portsEdit->setPlaceholderText(tr("2345:2345, 8080:8080"));
  m_workDirEdit = new QLineEdit(pwBox);
  m_workDirEdit->setObjectName(QStringLiteral("containerTargetWorkDirEdit"));
  m_workDirEdit->setAccessibleName(tr("Container Working Directory"));
  m_workDirEdit->setPlaceholderText(tr("/workspace"));
  pwRow->addWidget(m_portsEdit, 1);
  pwRow->addWidget(new QLabel(tr("WorkDir:"), pwBox));
  pwRow->addWidget(m_workDirEdit, 1);
  m_portsHintLabel = createInlineValidationHintLabel(
      QStringLiteral("containerTargetPortsValidationHint"), pwBox);
  pwVBox->addLayout(pwRow);
  pwVBox->addWidget(m_portsHintLabel);
  form->addRow(tr("Ports / WorkDir:"), pwBox);

  // User + Extra Flags
  auto* ufRow = new QHBoxLayout();
  ufRow->setSpacing(6);
  m_userEdit = new QLineEdit(this);
  m_userEdit->setObjectName(QStringLiteral("containerTargetUserEdit"));
  m_userEdit->setAccessibleName(tr("Container User or UID:GID"));
  m_userEdit->setPlaceholderText(tr("uid:gid (optional)"));
  m_extraFlagsEdit = new QLineEdit(this);
  m_extraFlagsEdit->setObjectName(QStringLiteral("containerTargetExtraFlagsEdit"));
  m_extraFlagsEdit->setAccessibleName(tr("Container Extra Flags"));
  m_extraFlagsEdit->setPlaceholderText(tr("Extra argv flags (e.g., --shm-size=2g)"));
  ufRow->addWidget(m_userEdit, 1);
  ufRow->addWidget(m_extraFlagsEdit, 2);
  form->addRow(tr("User / Extra Flags:"), ufRow);

  // Build inside container + debug server row
  auto* dbgRow = new QHBoxLayout();
  dbgRow->setSpacing(6);
  m_runBuildInsideCheck = new QCheckBox(tr("Run build inside container"), this);
  m_runBuildInsideCheck->setObjectName(QStringLiteral("containerTargetRunBuildInsideCheck"));
  m_runBuildInsideCheck->setAccessibleName(tr("Run Build Inside Container"));
  m_debugServerCombo = new QComboBox(this);
  m_debugServerCombo->setObjectName(QStringLiteral("containerTargetDebugServerCombo"));
  m_debugServerCombo->setAccessibleName(tr("Container Debug Server"));
  m_debugServerCombo->addItem(tr("gdbserver"), QStringLiteral("gdbserver"));
  m_debugServerCombo->addItem(tr("lldb-server"), QStringLiteral("lldb-server"));
  m_debugServerCombo->addItem(tr("None (Run Direct)"), QStringLiteral("none"));
  m_debugPortSpin = new QSpinBox(this);
  m_debugPortSpin->setObjectName(QStringLiteral("containerTargetDebugPortSpin"));
  m_debugPortSpin->setAccessibleName(tr("Container Debug Server Port"));
  m_debugPortSpin->setRange(1, 65535);
  m_debugPortSpin->setValue(2345);
  dbgRow->addWidget(m_runBuildInsideCheck);
  dbgRow->addWidget(new QLabel(tr("Debug Server:"), this));
  dbgRow->addWidget(m_debugServerCombo);
  dbgRow->addWidget(m_debugPortSpin);
  form->addRow(tr("Build / Debug:"), dbgRow);

  connect(m_probeBtn, &QPushButton::clicked, this, &ContainerTargetSettingsWidget::onProbeRuntime);
  connect(m_cancelProbeBtn, &QPushButton::clicked, this, [this]() { cancelActiveProbe(true); });
  connect(m_runtimeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
    if (!m_loading && m_activeProbeHandle) cancelActiveProbe(false);
  });
  connect(m_sourceModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
    updateSourceModeVisibility();
    updateValidationHints();
    if (!m_loading) {
      emit settingsChanged();
      emit beforeLaunchHintChanged();
    }
  });
  connect(m_imageEdit, &QLineEdit::textChanged, this, [this]() { updateValidationHints(); });
  connect(m_dockerfileEdit, &QLineEdit::textChanged, this, [this]() { updateValidationHints(); });
  connect(m_portsEdit, &QLineEdit::textChanged, this, [this]() { updateValidationHints(); });
  connect(m_addMountBtn, &QPushButton::clicked, this, [this]() {
    addMountRow(QString(), QStringLiteral("/data"), false);
    emit settingsChanged();
  });
  connect(m_mountWsBtn, &QPushButton::clicked, this, [this]() {
    addMountRow(m_workspaceRoot, QStringLiteral("/workspace"), false);
    emit settingsChanged();
  });
  connect(m_removeMountBtn, &QPushButton::clicked, this, [this]() {
    const int row = m_mountsTable->currentRow();
    if (row >= 0) {
      m_mountsTable->removeRow(row);
      emit settingsChanged();
    }
  });
  updateSourceModeVisibility();
  updateValidationHints();
}

ContainerTargetSettingsWidget::~ContainerTargetSettingsWidget() {
  cancelActiveProbe(false);
}

void ContainerTargetSettingsWidget::setWorkspaceTrusted(bool trusted) {
  ExecutionTargetSettingsWidget::setWorkspaceTrusted(trusted);
  if (m_probeBtn) {
    m_probeBtn->setEnabled(trusted && !m_activeProbeHandle);
    m_probeBtn->setToolTip(trusted ? tr("Check whether Docker or Podman is installed")
                                   : tr("Trust this workspace to probe container runtimes"));
  }
}

void ContainerTargetSettingsWidget::updateSourceModeVisibility() {
  const bool isDf = (m_sourceModeCombo->currentData().toString() == QLatin1String("dockerfile"));
  if (m_dockerfileRowWidget) m_dockerfileRowWidget->setVisible(isDf);
}

void ContainerTargetSettingsWidget::updateValidationHints() {
  const bool isDf = m_sourceModeCombo &&
                    (m_sourceModeCombo->currentData().toString() == QLatin1String("dockerfile"));
  const QString image = m_imageEdit ? m_imageEdit->text().trimmed() : QString();
  const QString dfPath = m_dockerfileEdit ? m_dockerfileEdit->text().trimmed() : QString();
  if (!isDf && image.isEmpty()) {
    updateInlineValidationHint(m_imageHintLabel,
                               tr("Required: container image name (e.g., ubuntu:24.04)."));
  } else if (isDf && image.isEmpty() && dfPath.isEmpty()) {
    updateInlineValidationHint(m_imageHintLabel, tr("Required: Dockerfile path or image tag."));
  } else {
    updateInlineValidationHint(m_imageHintLabel, QString());
  }

  QString portErr;
  const QString rawPorts = m_portsEdit ? m_portsEdit->text().trimmed() : QString();
  if (!rawPorts.isEmpty()) {
    const QStringList entries = rawPorts.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString& entryRaw : entries) {
      const QString entry = entryRaw.trimmed();
      if (entry.isEmpty()) continue;
      const QStringList parts = entry.split(QLatin1Char(':'));
      if (parts.size() < 1 || parts.size() > 3) {
        portErr = tr("Invalid port mapping '%1': expected host:container ports in 1-65535.").arg(entry);
        break;
      }
      const int startIdx = (parts.size() == 3) ? 1 : 0;
      for (int i = startIdx; i < parts.size(); ++i) {
        QString portPart = parts.at(i).trimmed();
        const int slashIdx = portPart.indexOf(QLatin1Char('/'));
        if (slashIdx >= 0) portPart = portPart.left(slashIdx);
        bool ok = false;
        const int portVal = portPart.toInt(&ok);
        if (!ok || portVal < 1 || portVal > 65535) {
          portErr = tr("Invalid port mapping '%1': ports must be integers in 1-65535.").arg(entry);
          break;
        }
      }
      if (!portErr.isEmpty()) break;
    }
  }
  updateInlineValidationHint(m_portsHintLabel, portErr);
}

void ContainerTargetSettingsWidget::addMountRow(const QString& hostPath,
                                                const QString& containerPath,
                                                bool readOnly) {
  const int row = m_mountsTable->rowCount();
  m_mountsTable->insertRow(row);
  m_mountsTable->setItem(row, kColHost, new QTableWidgetItem(hostPath));
  m_mountsTable->setItem(row, kColContainer, new QTableWidgetItem(containerPath));
  auto* roItem = new QTableWidgetItem();
  roItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
  roItem->setCheckState(readOnly ? Qt::Checked : Qt::Unchecked);
  m_mountsTable->setItem(row, kColRo, roItem);
}

void ContainerTargetSettingsWidget::cancelActiveProbe(bool reportCanceled) {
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
      m_availBadge->setToolTip(tr("Container runtime probe canceled."));
    }
    emit statusMessageChanged(tr("Container runtime probe canceled."), false);
  }
}

void ContainerTargetSettingsWidget::onProbeRuntime() {
  if (!m_workspaceTrusted) {
    emit statusMessageChanged(tr("Trust this workspace before probing Docker or Podman."), true);
    return;
  }
  cancelActiveProbe(false);

  const QString reqRuntime = m_runtimeCombo ? m_runtimeCombo->currentData().toString().trimmed().toLower()
                                            : QStringLiteral("auto");
  QStringList candidates;
  if (reqRuntime == QLatin1String("docker")) {
    candidates = {QStringLiteral("docker")};
  } else if (reqRuntime == QLatin1String("podman")) {
    candidates = {QStringLiteral("podman")};
  } else {
    candidates = {QStringLiteral("docker"), QStringLiteral("podman")};
  }

  if (m_probeBtn) m_probeBtn->setEnabled(false);
  if (m_cancelProbeBtn) m_cancelProbeBtn->setVisible(true);
  if (m_availBadge) {
    m_availBadge->setText(tr("Probing..."));
    m_availBadge->setToolTip(tr("Probing container runtime availability..."));
  }

  const uint64_t gen = ++m_probeGeneration;
  probeNextCandidate(candidates, 0, gen);
}

void ContainerTargetSettingsWidget::probeNextCandidate(const QStringList& candidates,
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
  const QPointer<ContainerTargetSettingsWidget> guard(this);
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
                                  ? tr("Workspace is untrusted; trust workspace to probe Docker/Podman.")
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
        const QString msg = tr("No supported container runtime found (%1).").arg(candidates.join(QStringLiteral(", ")));
        if (guard->m_availBadge) {
          guard->m_availBadge->setText(tr("Unavailable"));
          guard->m_availBadge->setToolTip(msg);
        }
        emit guard->statusMessageChanged(msg, true);
      });
}

void ContainerTargetSettingsWidget::loadFromConfig(const core::LaunchConfiguration& cfg) {
  m_loading = true;
  const auto& c = cfg.executionTarget.container;
  const QSignalBlocker b1(m_runtimeCombo);
  const QSignalBlocker b2(m_sourceModeCombo);
  const int rtIdx = m_runtimeCombo->findData(c.runtime.trimmed().toLower());
  m_runtimeCombo->setCurrentIndex(rtIdx >= 0 ? rtIdx : 0);
  const int srcIdx = m_sourceModeCombo->findData(c.sourceMode.trimmed().toLower());
  m_sourceModeCombo->setCurrentIndex(srcIdx >= 0 ? srcIdx : 0);
  m_imageEdit->setText(c.image);
  m_dockerfileEdit->setText(c.dockerfilePath.isEmpty() ? QStringLiteral("Dockerfile") : c.dockerfilePath);
  m_buildContextEdit->setText(c.buildContext.isEmpty() ? QStringLiteral(".") : c.buildContext);
  m_buildTargetEdit->setText(c.buildTarget);

  m_mountsTable->setRowCount(0);
  for (const auto& bm : c.bindMounts) {
    addMountRow(bm.hostPath, bm.containerPath, bm.readOnly);
  }
  m_portsEdit->setText(c.portMappings.join(QStringLiteral(", ")));
  m_workDirEdit->setText(c.containerWorkDir.isEmpty() ? QStringLiteral("/workspace") : c.containerWorkDir);
  m_userEdit->setText(c.userSpec);
  m_extraFlagsEdit->setText(c.extraFlags);
  m_runBuildInsideCheck->setChecked(c.runBuildInsideContainer);
  const int dbgIdx = m_debugServerCombo->findData(c.debugServer.trimmed().toLower());
  m_debugServerCombo->setCurrentIndex(dbgIdx >= 0 ? dbgIdx : 0);
  m_debugPortSpin->setValue(std::clamp(c.debugPort, 1, 65535));
  updateSourceModeVisibility();
  updateValidationHints();
  m_loading = false;
}

void ContainerTargetSettingsWidget::applyToConfig(core::LaunchConfiguration& cfg) const {
  auto& c = cfg.executionTarget.container;
  c.runtime = m_runtimeCombo->currentData().toString();
  c.sourceMode = m_sourceModeCombo->currentData().toString();
  c.image = m_imageEdit->text().trimmed();
  c.dockerfilePath = m_dockerfileEdit->text().trimmed();
  c.buildContext = m_buildContextEdit->text().trimmed();
  c.buildTarget = m_buildTargetEdit->text().trimmed();

  c.bindMounts.clear();
  for (int row = 0; row < m_mountsTable->rowCount(); ++row) {
    const QString host = m_mountsTable->item(row, kColHost) ? m_mountsTable->item(row, kColHost)->text().trimmed() : QString();
    const QString cont = m_mountsTable->item(row, kColContainer) ? m_mountsTable->item(row, kColContainer)->text().trimmed() : QString();
    if (host.isEmpty() && cont.isEmpty()) continue;
    const bool ro = m_mountsTable->item(row, kColRo) && m_mountsTable->item(row, kColRo)->checkState() == Qt::Checked;
    c.bindMounts.push_back({host, cont, ro});
  }
  c.portMappings.clear();
  for (const QString& raw : m_portsEdit->text().split(QLatin1Char(','), Qt::SkipEmptyParts)) {
    if (!raw.trimmed().isEmpty()) c.portMappings.append(raw.trimmed());
  }
  c.containerWorkDir = m_workDirEdit->text().trimmed();
  c.userSpec = m_userEdit->text().trimmed();
  c.extraFlags = m_extraFlagsEdit->text().trimmed();
  c.runBuildInsideContainer = m_runBuildInsideCheck->isChecked();
  c.debugServer = m_debugServerCombo->currentData().toString();
  c.debugPort = m_debugPortSpin->value();
}

}  // namespace gridlock::ui
