/**
 * @file NativeProviderSettingsWidget.cpp
 * @brief Implementation of `NativeProviderSettingsWidget`.
 */

#include "NativeProviderSettingsWidget.hpp"

#include "../../../core/managers/LaunchConfigParallel.hpp"
#include "../../../core/managers/LaunchConfigTemplates.hpp"
#include "../../../core/project/providers/BuildSystemRegistry.hpp"

#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSignalBlocker>

namespace gridlock::ui {

namespace {

bool isNativeSubtypeProvider(const QString& id) {
  return id == QLatin1String("native") || id == QLatin1String("cmake") ||
         id == QLatin1String("meson") || id == QLatin1String("ninja") ||
         id == QLatin1String("bazel") || id == QLatin1String("xmake") ||
         id == QLatin1String("spack") || id == QLatin1String("single_file_mpi");
}

QString parallelRuntimeDisplayName(const QString& id) {
  if (id == QLatin1String("mpi")) return QObject::tr("MPI");
  if (id == QLatin1String("openmp")) return QObject::tr("OpenMP");
  if (id == QLatin1String("hybrid_mpi_openmp")) return QObject::tr("Hybrid MPI + OpenMP");
  if (id == QLatin1String("pthreads")) return QObject::tr("Pthreads / Multi-Threaded");
  return core::providerDisplayBadge(id);
}

}  // namespace

NativeProviderSettingsWidget::NativeProviderSettingsWidget(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("NativeProviderSettingsWidget"));
  auto* form = new QFormLayout(this);
  form->setContentsMargins(2, 4, 2, 2);
  form->setSpacing(6);

  m_providerInfoLabel = new QLabel(this);
  m_providerInfoLabel->setObjectName(QStringLiteral("nativeProviderInfoLabel"));
  m_providerInfoLabel->setWordWrap(true);
  form->addRow(m_providerInfoLabel);

  m_subtypeLabel = new QLabel(tr("Build System:"), this);
  m_subtypeCombo = new QComboBox(this);
  m_subtypeCombo->setObjectName(QStringLiteral("launchConfigNativeSubtypeCombo"));
  m_subtypeCombo->setAccessibleName(tr("Native C/C++ build system selector"));
  m_subtypeCombo->addItem(tr("Auto-Detect (CMake / Meson / Ninja / Bazel / MPI)"), QStringLiteral("native"));
  m_subtypeCombo->addItem(tr("CMake"), QStringLiteral("cmake"));
  m_subtypeCombo->addItem(tr("Meson"), QStringLiteral("meson"));
  m_subtypeCombo->addItem(tr("Ninja"), QStringLiteral("ninja"));
  m_subtypeCombo->addItem(tr("Bazel"), QStringLiteral("bazel"));
  m_subtypeCombo->addItem(tr("Xmake"), QStringLiteral("xmake"));
  m_subtypeCombo->addItem(tr("Spack"), QStringLiteral("spack"));
  m_subtypeCombo->addItem(tr("Single-File MPI"), QStringLiteral("single_file_mpi"));
  form->addRow(m_subtypeLabel, m_subtypeCombo);

  m_profileLabel = new QLabel(tr("Build Profile:"), this);
  m_buildProfileCombo = new QComboBox(this);
  m_buildProfileCombo->setObjectName(QStringLiteral("launchConfigBuildProfileCombo"));
  m_buildProfileCombo->setAccessibleName(tr("Build profile selector"));
  m_buildProfileCombo->addItems({QStringLiteral("Debug"), QStringLiteral("Release"),
                                 QStringLiteral("RelWithDebInfo"), QStringLiteral("Sanitizers"),
                                 QStringLiteral("FP-Trap")});
  form->addRow(m_profileLabel, m_buildProfileCombo);

  m_targetLabel = new QLabel(tr("Build Target / Goal:"), this);
  m_buildTargetEdit = new QLineEdit(this);
  m_buildTargetEdit->setObjectName(QStringLiteral("launchConfigBuildTargetEdit"));
  m_buildTargetEdit->setAccessibleName(tr("Build target or goal override"));
  m_buildTargetEdit->setPlaceholderText(tr("optional target name (e.g. //:app, all, solver)"));
  form->addRow(m_targetLabel, m_buildTargetEdit);

  m_extraArgsLabel = new QLabel(tr("Extra Build Flags:"), this);
  m_extraArgsEdit = new QLineEdit(this);
  m_extraArgsEdit->setObjectName(QStringLiteral("launchConfigExtraBuildArgsEdit"));
  m_extraArgsEdit->setAccessibleName(tr("Extra build flags"));
  m_extraArgsEdit->setPlaceholderText(tr("optional extra build flags"));
  form->addRow(m_extraArgsLabel, m_extraArgsEdit);

  m_scriptCmdLabel = new QLabel(tr("Build Script (argv):"), this);
  m_scriptCmdEdit = new QLineEdit(this);
  m_scriptCmdEdit->setObjectName(QStringLiteral("genericScriptCommandEdit"));
  m_scriptCmdEdit->setAccessibleName(tr("Custom build script command and arguments"));
  m_scriptCmdEdit->setPlaceholderText(tr("e.g. ./scripts/build.sh --debug (executed directly without /bin/sh)"));
  form->addRow(m_scriptCmdLabel, m_scriptCmdEdit);

  m_remoteEndpointLabel = new QLabel(tr("Remote Endpoint:"), this);
  m_remoteEndpointEdit = new QLineEdit(this);
  m_remoteEndpointEdit->setObjectName(QStringLiteral("attachRemoteEndpointEdit"));
  m_remoteEndpointEdit->setAccessibleName(tr("Remote gdbserver or DAP host:port endpoint"));
  m_remoteEndpointEdit->setPlaceholderText(tr("e.g. 127.0.0.1:2345 (leave empty for local PID attach)"));
  form->addRow(m_remoteEndpointLabel, m_remoteEndpointEdit);

  m_attachPidLabel = new QLabel(tr("Attach PID:"), this);
  m_attachPidEdit = new QLineEdit(this);
  m_attachPidEdit->setObjectName(QStringLiteral("attachPidEdit"));
  m_attachPidEdit->setAccessibleName(tr("Local process ID to attach"));
  m_attachPidEdit->setPlaceholderText(tr("optional numeric PID (prompted at launch if empty)"));
  form->addRow(m_attachPidLabel, m_attachPidEdit);

  connect(m_subtypeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
          [this](int) { updateProviderInfoLabel(); });

  updateFieldVisibility();
}

void NativeProviderSettingsWidget::loadFromConfig(const core::LaunchConfiguration& cfg) {
  m_providerId = cfg.providerId.trimmed().toLower();
  if (m_providerId.isEmpty()) m_providerId = QStringLiteral("native");

  {
    const QSignalBlocker b(m_subtypeCombo);
    const QString subtypeKey =
        core::LaunchConfigParallel::isParallelProviderId(m_providerId)
            ? cfg.providerOptions.value(QStringLiteral("build_system")).trimmed().toLower()
            : m_providerId;
    const int idx = m_subtypeCombo->findData(subtypeKey.isEmpty() ? QStringLiteral("native") : subtypeKey);
    m_subtypeCombo->setCurrentIndex(idx >= 0 ? idx : 0);
  }
  {
    const QSignalBlocker b(m_buildProfileCombo);
    const int pIdx = m_buildProfileCombo->findText(cfg.buildProfile, Qt::MatchFixedString);
    m_buildProfileCombo->setCurrentIndex(pIdx >= 0 ? pIdx : 0);
  }
  m_buildTargetEdit->setText(cfg.buildTarget);
  m_extraArgsEdit->setText(cfg.extraBuildArgs);
  m_scriptCmdEdit->setText(cfg.providerOptions.value(QStringLiteral("script_command")));
  m_remoteEndpointEdit->setText(cfg.providerOptions.value(QStringLiteral("remote_endpoint")));
  m_attachPidEdit->setText(cfg.providerOptions.value(QStringLiteral("attach_pid")));
  updateFieldVisibility();
}

void NativeProviderSettingsWidget::applyToConfig(core::LaunchConfiguration& cfg) const {
  if (isNativeSubtypeProvider(m_providerId)) {
    const QString sub = m_subtypeCombo->currentData().toString().trimmed().toLower();
    cfg.providerId = sub.isEmpty() ? QStringLiteral("native") : sub;
    cfg.providerOptions.remove(QStringLiteral("build_system"));
  } else if (core::LaunchConfigParallel::isParallelProviderId(m_providerId)) {
    cfg.providerId = m_providerId;
    const QString sub = m_subtypeCombo->currentData().toString().trimmed().toLower();
    if (!sub.isEmpty() && sub != QLatin1String("native") && sub != QLatin1String("auto")) {
      cfg.providerOptions.insert(QStringLiteral("build_system"), sub);
    } else {
      cfg.providerOptions.remove(QStringLiteral("build_system"));
    }
  } else {
    cfg.providerId = m_providerId;
  }
  cfg.buildProfile = m_buildProfileCombo->currentText();
  cfg.buildTarget = m_buildTargetEdit->text().trimmed();
  cfg.extraBuildArgs = m_extraArgsEdit->text().trimmed();

  if (m_providerId == QLatin1String("generic_script")) {
    const QString cmd = m_scriptCmdEdit->text().trimmed();
    if (!cmd.isEmpty()) cfg.providerOptions.insert(QStringLiteral("script_command"), cmd);
    else cfg.providerOptions.remove(QStringLiteral("script_command"));
  } else if (m_providerId == QLatin1String("attach_remote")) {
    const QString ep = m_remoteEndpointEdit->text().trimmed();
    const QString pid = m_attachPidEdit->text().trimmed();
    if (!ep.isEmpty()) cfg.providerOptions.insert(QStringLiteral("remote_endpoint"), ep);
    else cfg.providerOptions.remove(QStringLiteral("remote_endpoint"));
    if (!pid.isEmpty()) cfg.providerOptions.insert(QStringLiteral("attach_pid"), pid);
    else cfg.providerOptions.remove(QStringLiteral("attach_pid"));
  }
}

void NativeProviderSettingsWidget::setWorkspaceTrusted(bool trusted) {
  m_workspaceTrusted = trusted;
  updateFieldVisibility();
}

void NativeProviderSettingsWidget::updateFieldVisibility() {
  const bool isAttach = (m_providerId == QLatin1String("attach_remote"));
  const bool isGeneric = (m_providerId == QLatin1String("generic_script"));
  const bool isNative = isNativeSubtypeProvider(m_providerId);
  const bool isParallel = core::LaunchConfigParallel::isParallelProviderId(m_providerId);
  const bool showSubtype = isNative || isParallel;

  m_subtypeLabel->setVisible(showSubtype);
  m_subtypeCombo->setVisible(showSubtype);
  m_profileLabel->setVisible(!isAttach);
  m_buildProfileCombo->setVisible(!isAttach);
  m_targetLabel->setVisible(!isAttach && !isGeneric);
  m_buildTargetEdit->setVisible(!isAttach && !isGeneric);
  m_extraArgsLabel->setVisible(!isAttach);
  m_extraArgsEdit->setVisible(!isAttach);
  m_scriptCmdLabel->setVisible(isGeneric);
  m_scriptCmdEdit->setVisible(isGeneric);
  m_remoteEndpointLabel->setVisible(isAttach);
  m_remoteEndpointEdit->setVisible(isAttach);
  m_attachPidLabel->setVisible(isAttach);
  m_attachPidEdit->setVisible(isAttach);

  updateProviderInfoLabel();
}

void NativeProviderSettingsWidget::updateProviderInfoLabel() {
  const bool isAttach = (m_providerId == QLatin1String("attach_remote"));
  const bool isGeneric = (m_providerId == QLatin1String("generic_script"));
  const bool isNative = isNativeSubtypeProvider(m_providerId);
  const bool isParallel = core::LaunchConfigParallel::isParallelProviderId(m_providerId);

  if (isAttach) {
    m_providerInfoLabel->setText(
        tr("Attach to a running local PID or connect to a remote gdbserver / DAP endpoint."));
  } else if (isGeneric) {
    m_providerInfoLabel->setText(
        m_workspaceTrusted
            ? tr("Custom Build Script runs argv directly via IProcessRunner (no shell interpolation). Configure [build.generic] in .gridlock/workspace.toml or enter argv below.")
            : tr("Workspace is untrusted: Custom Build Script execution is blocked until this workspace is trusted."));
  } else if (m_providerId == QLatin1String("fpm")) {
    m_providerInfoLabel->setText(
        tr("Fortran Package Manager (FPM): selects build profile and optional executable target from fpm.toml."));
  } else if (isParallel) {
    const QString runtimeName = parallelRuntimeDisplayName(m_providerId);
    const QString subId = m_subtypeCombo->currentData().toString().trimmed().toLower();
    if (subId.isEmpty() || subId == QLatin1String("native")) {
      m_providerInfoLabel->setText(
          tr("%1 runtime configuration using Auto-Detect build settings (CMake, Meson, Ninja, Bazel, Xmake, Spack, or Single-File MPI).")
              .arg(runtimeName));
    } else {
      m_providerInfoLabel->setText(
          tr("%1 runtime configuration using %2 build settings.")
              .arg(runtimeName, m_subtypeCombo->currentText()));
    }
  } else if (!isNative) {
    const auto provider = core::BuildSystemRegistry::instance().providerById(m_providerId);
    const QString name = provider ? provider->displayName() : core::providerDisplayBadge(m_providerId);
    m_providerInfoLabel->setText(
        tr("Registered build provider: %1 (%2).").arg(name, m_providerId));
  } else {
    m_providerInfoLabel->setText(
        tr("C/C++ & HPC native build configuration (CMake, Meson, Ninja, Bazel, Xmake, Spack, or Single-File MPI)."));
  }
}

}  // namespace gridlock::ui
