/**
 * @file PolyglotBuildDialogActions.cpp
 * @brief Settings load/save, trust-gated tool probing, manifest views, and action dispatch
 *        for PolyglotBuildDialog.
 */

#include "PolyglotBuildDialog.hpp"

#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/project/ToolchainProjectDetector.hpp"
#include "../../../core/project/ToolchainBuildRunner.hpp"
#include "../../utils/FileDialogHelper.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTableWidget>

namespace gridlock::ui {

namespace {

constexpr int kPageRust = 0;
constexpr int kPageOdin = 1;
constexpr int kPageZig = 2;

void setOrAddComboText(QComboBox* cb, const QString& text) {
  if (!cb) return;
  const QString t = text.trimmed();
  if (t.isEmpty()) {
    cb->setCurrentIndex(0);
    return;
  }
  const int idx = cb->findText(t, Qt::MatchFixedString);
  if (idx >= 0) {
    cb->setCurrentIndex(idx);
  } else if (cb->isEditable()) {
    cb->setCurrentText(t);
  } else {
    cb->addItem(t, t);
    cb->setCurrentIndex(cb->count() - 1);
  }
}

QString statusLabelForAction(core::ToolchainBuildAction action, const QString& systemName) {
  switch (action) {
    case core::ToolchainBuildAction::Check:
      return QStringLiteral("CHECKING [%1]").arg(systemName);
    case core::ToolchainBuildAction::Test:
    case core::ToolchainBuildAction::TestNoRun:
      return QStringLiteral("TESTING [%1]").arg(systemName);
    case core::ToolchainBuildAction::Clean:
      return QStringLiteral("CLEANING [%1]").arg(systemName);
    case core::ToolchainBuildAction::Build:
    default:
      return QStringLiteral("BUILDING [%1]").arg(systemName);
  }
}

}  // namespace

void PolyglotBuildDialog::loadWorkspaceSettingsToUi() {
  const auto s = core::ToolchainProjectDetector::loadWorkspaceSettings(m_workspaceRoot);
  m_loadedSettings = s;
  {
    const QSignalBlocker b(m_overrideCombo);
    const int idx = m_overrideCombo->findData(s.buildSystemOverride.trimmed().toLower());
    m_overrideCombo->setCurrentIndex(idx >= 0 ? idx : 0);
  }
  if (!s.rustToolchain.isEmpty()) setOrAddComboText(m_rustToolchainCombo, s.rustToolchain);
  setOrAddComboText(m_rustPackageCombo, s.cargoPackage);
  setOrAddComboText(m_rustBinCombo, s.cargoBin);
  setOrAddComboText(m_rustProfileCombo, s.cargoProfile);
  m_rustFeaturesEdit->setText(s.cargoFeatures);
  m_rustNoDefaultFeatCheck->setChecked(s.cargoNoDefaultFeatures);
  m_rustTargetEdit->setText(s.cargoTargetTriple);
  m_rustExtraArgsEdit->setText(s.cargoExtraArgs);
  m_rustDebuggerEdit->setText(!s.rustGdbPath.isEmpty() ? s.rustGdbPath : s.rustLldbPath);

  m_odinExeEdit->setText(s.odinPath);
  m_odinModeCombo->setCurrentIndex(s.odinSingleFileMode ? 1 : 0);
  m_odinSingleFileEdit->setText(s.odinSingleFile);
  m_odinDebugPresetCheck->setChecked(s.odinDebugPreset);
  setOrAddComboText(m_odinOptCombo, s.odinOptMode);
  setOrAddComboText(m_odinBuildModeCombo, s.odinBuildMode);
  m_odinExtraCollectionsEdit->setText(s.odinExtraCollections);
  m_odinExtraArgsEdit->setText(s.odinExtraArgs);
  m_odinVetCheck->setChecked(s.odinVet);
  m_odinStrictStyleCheck->setChecked(s.odinStrictStyle);
  m_odinJsonErrorsCheck->setChecked(s.odinJsonErrors);
  m_odinKeepTestExeCheck->setChecked(s.odinKeepTestExecutable);
  m_odinOutputEdit->setText(s.outputBinaryOverride);

  m_zigExeEdit->setText(s.zigPath);
  setOrAddComboText(m_zigStepCombo, s.zigStep);
  setOrAddComboText(m_zigOptimizeCombo, s.zigOptimize);
  m_zigTargetEdit->setText(s.zigTargetTriple);
  m_zigExtraArgsEdit->setText(s.zigExtraArgs);
}

core::ToolchainWorkspaceSettings PolyglotBuildDialog::collectSettingsFromUi() const {
  core::ToolchainWorkspaceSettings s = m_loadedSettings;
  s.buildSystemOverride = m_overrideCombo->currentData().toString();
  const QString tcText = m_rustToolchainCombo->currentText().trimmed();
  s.rustToolchain = (tcText == tr("(Default)")) ? QString() : tcText;
  s.cargoPackage = m_rustPackageCombo->currentText().trimmed();
  s.cargoBin = m_rustBinCombo->currentText().trimmed();
  s.cargoProfile = m_rustProfileCombo->currentText().trimmed();
  s.cargoFeatures = m_rustFeaturesEdit->text().trimmed();
  s.cargoNoDefaultFeatures = m_rustNoDefaultFeatCheck->isChecked();
  s.cargoTargetTriple = m_rustTargetEdit->text().trimmed();
  s.cargoExtraArgs = m_rustExtraArgsEdit->text().trimmed();
  const QString dbg = m_rustDebuggerEdit->text().trimmed();
  s.rustGdbPath.clear();
  s.rustLldbPath.clear();
  if (dbg.contains(QStringLiteral("lldb"), Qt::CaseInsensitive)) s.rustLldbPath = dbg;
  else s.rustGdbPath = dbg;

  s.odinPath = m_odinExeEdit->text().trimmed();
  s.odinSingleFileMode = m_odinModeCombo->currentData().toBool();
  s.odinSingleFile = m_odinSingleFileEdit->text().trimmed();
  s.odinDebugPreset = m_odinDebugPresetCheck->isChecked();
  s.odinOptMode = m_odinOptCombo->currentText().trimmed();
  s.odinBuildMode = m_odinBuildModeCombo->currentText().trimmed();
  s.odinExtraCollections = m_odinExtraCollectionsEdit->text().trimmed();
  s.odinExtraArgs = m_odinExtraArgsEdit->text().trimmed();
  s.odinVet = m_odinVetCheck->isChecked();
  s.odinStrictStyle = m_odinStrictStyleCheck->isChecked();
  s.odinJsonErrors = m_odinJsonErrorsCheck->isChecked();
  s.odinKeepTestExecutable = m_odinKeepTestExeCheck->isChecked();
  s.outputBinaryOverride = m_odinOutputEdit->text().trimmed();

  s.zigPath = m_zigExeEdit->text().trimmed();
  s.zigStep = m_zigStepCombo->currentText().trimmed();
  s.zigOptimize = m_zigOptimizeCombo->currentText().trimmed();
  s.zigTargetTriple = m_zigTargetEdit->text().trimmed();
  s.zigExtraArgs = m_zigExtraArgsEdit->text().trimmed();
  return s;
}

void PolyglotBuildDialog::saveSettingsFromUi() {
  m_loadedSettings = collectSettingsFromUi();
  (void)core::ToolchainProjectDetector::saveWorkspaceSettings(m_workspaceRoot, m_loadedSettings);
}

void PolyglotBuildDialog::refreshProjectState() {
  const QString ov = m_overrideCombo->currentData().toString();
  m_detection = core::ToolchainProjectDetector::detectProject(m_targetPath, m_workspaceRoot, ov);
  // Never execute custom workspace-configured odin_path / zig_path until workspace is trusted.
  m_tools = core::ToolchainBuildRunner::detectTools(m_odinExeEdit->text().trimmed(),
                                                   m_zigExeEdit->text().trimmed(), isWorkspaceTrusted());

  m_modeBadge->setText(tr("Mode: %1").arg(core::ToolchainProjectDetector::kindDisplayName(m_detection.kind)));
  const QString displayRoot = !m_detection.projectRoot.isEmpty() ? m_detection.projectRoot : m_workspaceRoot;
  m_rootLabel->setText(displayRoot);

  {
    const QSignalBlocker b(m_subprojectCombo);
    m_subprojectCombo->clear();
    if (!m_detection.subprojectDirs.isEmpty()) {
      m_subprojectCombo->addItem(tr("Workspace Root"), m_workspaceRoot);
      for (const QString& sub : m_detection.subprojectDirs) {
        const QString rel = QDir(m_workspaceRoot).relativeFilePath(sub);
        m_subprojectCombo->addItem(rel, sub);
      }
      const int idx = m_subprojectCombo->findData(m_detection.projectRoot);
      if (idx >= 0) m_subprojectCombo->setCurrentIndex(idx);
      m_subprojectCombo->setVisible(true);
    } else {
      m_subprojectCombo->setVisible(false);
    }
  }

  populateStaticManifestViews();
  updatePageFromDetection();
  updateTrustUiState();
}

void PolyglotBuildDialog::populateStaticManifestViews() {
  if (m_detection.cargo.parseOk) {
    if (!m_detection.cargo.rustToolchainChannel.isEmpty() &&
        m_rustToolchainCombo->findText(m_detection.cargo.rustToolchainChannel) < 0) {
      m_rustToolchainCombo->addItem(m_detection.cargo.rustToolchainChannel);
    }
    for (const auto& t : m_detection.cargo.targets) {
      if (t.kind == QLatin1String("bin") && m_rustBinCombo->findText(t.name) < 0) {
        m_rustBinCombo->addItem(t.name);
      }
    }
    if (!m_detection.cargo.packageName.isEmpty() &&
        m_rustPackageCombo->findText(m_detection.cargo.packageName) < 0) {
      m_rustPackageCombo->addItem(m_detection.cargo.packageName);
    }
    QStringList parts;
    if (m_detection.cargo.isWorkspace) {
      parts << tr("Workspace members (%1): %2")
                   .arg(m_detection.cargo.workspaceMembers.size())
                   .arg(m_detection.cargo.workspaceMembers.join(QStringLiteral(", ")));
    }
    if (!m_detection.cargo.packageName.isEmpty()) {
      parts << tr("Package: %1 %2").arg(m_detection.cargo.packageName, m_detection.cargo.packageVersion);
    }
    if (!m_detection.cargo.features.isEmpty()) {
      parts << tr("Features: %1").arg(m_detection.cargo.features.join(QStringLiteral(", ")));
    }
    if (!m_detection.cargo.rustToolchainChannel.isEmpty()) {
      parts << tr("rust-toolchain: %1").arg(m_detection.cargo.rustToolchainChannel);
    }
    m_rustManifestSummary->setText(parts.join(QStringLiteral(" | ")));
  } else if (m_detection.kind == core::ToolchainBuildKind::RustStandalone) {
    m_rustManifestSummary->setText(tr("Standalone Rust source: %1").arg(m_detection.singleSourceFile));
  } else {
    m_rustManifestSummary->setText(tr("No Cargo.toml detected in active target directory."));
  }

  if (m_tools.systemCargoShadowsRustup && !m_tools.cargoShadowWarning.isEmpty()) {
    m_rustShadowWarnLabel->setText(m_tools.cargoShadowWarning);
    m_rustShadowWarnLabel->setVisible(true);
  } else {
    m_rustShadowWarnLabel->setVisible(false);
  }

  m_odinCollectionsTable->setRowCount(0);
  for (const auto& c : m_detection.odin.collections) {
    const int row = m_odinCollectionsTable->rowCount();
    m_odinCollectionsTable->insertRow(row);
    m_odinCollectionsTable->setItem(row, 0, new QTableWidgetItem(c.name));
    m_odinCollectionsTable->setItem(row, 1, new QTableWidgetItem(c.path));
  }
  if (!m_detection.singleSourceFile.isEmpty() && m_odinSingleFileEdit->text().trimmed().isEmpty() &&
      m_detection.singleSourceFile.endsWith(QStringLiteral(".odin"), Qt::CaseInsensitive)) {
    m_odinSingleFileEdit->setText(m_detection.singleSourceFile);
  }
  updateOdinVersionBanner();

  if (m_detection.zig.parseOk) {
    QStringList parts;
    if (!m_detection.zig.name.isEmpty()) parts << tr("Package: %1").arg(m_detection.zig.name);
    if (!m_detection.zig.version.isEmpty()) parts << tr("Version: %1").arg(m_detection.zig.version);
    if (!m_detection.zig.dependencies.isEmpty()) {
      parts << tr("Dependencies (%1): %2")
                   .arg(m_detection.zig.dependencies.size())
                   .arg(m_detection.zig.dependencies.join(QStringLiteral(", ")));
    }
    m_zigZonSummaryLabel->setText(parts.isEmpty() ? tr("Parsed build.zig.zon successfully.")
                                                  : parts.join(QStringLiteral(" | ")));
  } else if (!m_detection.zig.parseError.isEmpty()) {
    m_zigZonSummaryLabel->setText(tr("build.zig.zon warning: %1").arg(m_detection.zig.parseError));
  } else {
    m_zigZonSummaryLabel->setText(tr("No build.zig.zon present (standalone or unversioned build.zig)."));
  }
  updateZigVersionBanner();
}

void PolyglotBuildDialog::updateOdinVersionBanner() {
  if (m_tools.customOdinPathDeferred) {
    m_odinVersionBadge->setText(tr("Workspace untrusted: custom tool path not probed."));
    return;
  }
  if (m_tools.odinRejected) {
    m_odinVersionBadge->setText(m_tools.odinRejectionReason);
    return;
  }
  if (!m_tools.hasOdin) {
    m_odinVersionBadge->setText(tr("Odin compiler not found (configure odin_path or install Odin)."));
    return;
  }
  m_odinVersionBadge->setText(tr("OK: %1 (%2)").arg(m_tools.odinVersion, m_tools.odinPath));
}

void PolyglotBuildDialog::updateZigVersionBanner() {
  if (m_tools.customZigPathDeferred) {
    m_zigVersionBadge->setText(tr("Workspace untrusted: custom tool path not probed."));
    return;
  }
  const QString installed = m_tools.zigVersion;
  const QString minVer = m_detection.zig.minimumZigVersion;
  if (!m_tools.hasZig) {
    m_zigVersionBadge->setText(tr("Zig executable not found (configure zig_path for anyzig/zvm/zigup)."));
    return;
  }
  if (minVer.isEmpty()) {
    m_zigVersionBadge->setText(tr("zig %1 (no minimum_zig_version constraint)").arg(installed));
    return;
  }
  const int cmp = core::ToolchainProjectDetector::compareSemver(installed, minVer);
  if (cmp < 0) {
    m_zigVersionBadge->setText(
        tr("Warning: zig %1 is older than minimum_zig_version %2 in build.zig.zon.").arg(installed, minVer));
  } else {
    m_zigVersionBadge->setText(tr("OK: zig %1 satisfies minimum_zig_version %2.").arg(installed, minVer));
  }
}

void PolyglotBuildDialog::updatePageFromDetection() {
  switch (m_detection.kind) {
    case core::ToolchainBuildKind::Odin:
      m_pages->setCurrentIndex(kPageOdin);
      break;
    case core::ToolchainBuildKind::ZigBuild:
    case core::ToolchainBuildKind::ZigStandalone:
      m_pages->setCurrentIndex(kPageZig);
      break;
    case core::ToolchainBuildKind::Cargo:
    case core::ToolchainBuildKind::RustStandalone:
    default:
      m_pages->setCurrentIndex(kPageRust);
      break;
  }
}

void PolyglotBuildDialog::updateTrustUiState() {
  const bool trusted = isWorkspaceTrusted();
  m_trustBanner->setVisible(!trusted);

  m_rustRefreshBtn->setEnabled(trusted);
  m_rustCheckBtn->setEnabled(trusted);
  m_rustBuildBtn->setEnabled(trusted);
  m_rustBuildTestsBtn->setEnabled(trusted);
  m_rustCleanBtn->setEnabled(trusted);

  m_odinCheckBtn->setEnabled(trusted);
  m_odinBuildBtn->setEnabled(trusted);
  m_odinBuildTestsBtn->setEnabled(trusted);
  m_odinCleanBtn->setEnabled(trusted);

  m_zigRefreshStepsBtn->setEnabled(trusted && m_detection.kind == core::ToolchainBuildKind::ZigBuild);
  m_zigBuildBtn->setEnabled(trusted);
  m_zigTestBtn->setEnabled(trusted);
  m_zigCleanBtn->setEnabled(trusted);
}

void PolyglotBuildDialog::showStatusMessage(const QString& text, bool isError) {
  m_statusLabel->setText(text);
  m_statusLabel->setProperty("isError", isError);
}

void PolyglotBuildDialog::onTrustWorkspaceClicked() {
  const QString root = !m_workspaceRoot.isEmpty() ? m_workspaceRoot : m_detection.projectRoot;
  if (root.isEmpty()) return;
  core::ConfigManager::instance().trustWorkspace(root);
  refreshProjectState();
  showStatusMessage(tr("Trusted workspace %1 in global config.toml.").arg(root));
}

void PolyglotBuildDialog::onSubprojectChanged(int idx) {
  if (idx < 0) return;
  const QString dir = m_subprojectCombo->itemData(idx).toString();
  if (!dir.isEmpty()) {
    m_targetPath = dir;
    refreshProjectState();
  }
}

void PolyglotBuildDialog::onOverrideChanged(int) {
  refreshProjectState();
}

void PolyglotBuildDialog::onRefreshRustMetadata() {
  const auto s = collectSettingsFromUi();
  const auto rp = core::ToolchainBuildRunner::queryRustupToolchains(m_workspaceRoot);
  if (rp.ok) {
    const QString prev = m_rustToolchainCombo->currentText();
    m_rustToolchainCombo->clear();
    m_rustToolchainCombo->addItem(tr("(Default)"), QString());
    for (const auto& tc : rp.toolchains) {
      m_rustToolchainCombo->addItem(tc.name, tc.name);
    }
    if (!prev.isEmpty()) setOrAddComboText(m_rustToolchainCombo, prev);
  }
  if (rp.systemCargoShadowsRustup && !rp.warningMessage.isEmpty()) {
    m_rustShadowWarnLabel->setText(rp.warningMessage);
    m_rustShadowWarnLabel->setVisible(true);
  }
  const auto md = core::ToolchainBuildRunner::queryCargoMetadata(m_workspaceRoot, m_detection.projectRoot, s.rustToolchain);
  if (!md.ok) {
    showStatusMessage(md.errorMessage, true);
    return;
  }
  m_rustPackageCombo->clear();
  m_rustPackageCombo->addItem(QString());
  for (const QString& pkg : md.packages) m_rustPackageCombo->addItem(pkg);
  m_rustBinCombo->clear();
  m_rustBinCombo->addItem(QString());
  for (const auto& t : md.targets) {
    if (t.kind == QLatin1String("bin") && m_rustBinCombo->findText(t.name) < 0) {
      m_rustBinCombo->addItem(t.name);
    }
  }
  showStatusMessage(tr("Loaded %1 package(s) and %2 target(s) from cargo metadata.")
                        .arg(md.packages.size())
                        .arg(md.targets.size()));
}

void PolyglotBuildDialog::onRunCargoAction(core::ToolchainBuildAction action) {
  saveSettingsFromUi();
  const auto s = collectSettingsFromUi();
  QString err;
  QString expectedBin;
  core::BuildCommandSpec spec;
  if (m_detection.kind == core::ToolchainBuildKind::RustStandalone) {
    if (action == core::ToolchainBuildAction::Clean) {
      spec = core::ToolchainBuildRunner::buildRustcStandaloneCleanCommand(m_workspaceRoot, m_detection.singleSourceFile,
                                                                         s, &expectedBin, &err);
    } else {
      spec = core::ToolchainBuildRunner::buildRustcStandaloneCommand(m_workspaceRoot, m_detection.singleSourceFile, s,
                                                                    &expectedBin, &err);
    }
  } else {
    spec = core::ToolchainBuildRunner::buildCargoCommand(m_workspaceRoot, m_detection, s, action, &err);
  }
  if (spec.isEmpty()) {
    showStatusMessage(err.isEmpty() ? tr("Cannot start Cargo action.") : err, true);
    return;
  }
  emit runBuildCommandRequested(spec, statusLabelForAction(action, QStringLiteral("Cargo")), expectedBin);
}

void PolyglotBuildDialog::onBrowseOdinExecutable() {
  const QString picked = FileDialogHelper::getOpenFileName(this, tr("Select Odin Executable"), QString(), QString());
  if (!picked.trimmed().isEmpty()) {
    m_odinExeEdit->setText(picked.trimmed());
    m_tools = core::ToolchainBuildRunner::detectTools(picked.trimmed(), m_zigExeEdit->text().trimmed(),
                                                     isWorkspaceTrusted());
    updateOdinVersionBanner();
  }
}

void PolyglotBuildDialog::onRunOdinAction(core::ToolchainBuildAction action) {
  saveSettingsFromUi();
  const auto s = collectSettingsFromUi();
  QString err;
  QString expectedBin;
  const auto spec =
      core::ToolchainBuildRunner::buildOdinCommand(m_workspaceRoot, m_detection, s, action, &expectedBin, &err);
  if (spec.isEmpty()) {
    showStatusMessage(err.isEmpty() ? tr("Cannot start Odin action.") : err, true);
    return;
  }
  emit runBuildCommandRequested(spec, statusLabelForAction(action, QStringLiteral("Odin")), expectedBin);
}

void PolyglotBuildDialog::onBrowseZigExecutable() {
  const QString picked = FileDialogHelper::getOpenFileName(this, tr("Select Zig Executable"), QString(), QString());
  if (!picked.trimmed().isEmpty()) {
    m_zigExeEdit->setText(picked.trimmed());
    m_tools = core::ToolchainBuildRunner::detectTools(m_odinExeEdit->text().trimmed(), picked.trimmed(),
                                                     isWorkspaceTrusted());
    updateZigVersionBanner();
  }
}

void PolyglotBuildDialog::onRefreshZigSteps() {
  const auto res = core::ToolchainBuildRunner::queryZigBuildSteps(m_workspaceRoot, m_detection.projectRoot,
                                                                 m_zigExeEdit->text().trimmed());
  if (!res.ok) {
    showStatusMessage(res.errorMessage, true);
    return;
  }
  const QString prev = m_zigStepCombo->currentText();
  m_zigStepCombo->clear();
  for (const auto& st : res.steps) {
    const int idx = m_zigStepCombo->count();
    m_zigStepCombo->addItem(st.name, st.name);
    if (!st.description.isEmpty()) m_zigStepCombo->setItemData(idx, st.description, Qt::ToolTipRole);
  }
  if (!prev.isEmpty()) setOrAddComboText(m_zigStepCombo, prev);
  showStatusMessage(tr("Discovered %1 Zig build step(s).").arg(res.steps.size()));
}

void PolyglotBuildDialog::onRunZigAction(core::ToolchainBuildAction action) {
  saveSettingsFromUi();
  const auto s = collectSettingsFromUi();
  QString err;
  QString expectedBin;
  const auto spec =
      core::ToolchainBuildRunner::buildZigCommand(m_workspaceRoot, m_detection, s, action, &expectedBin, &err);
  if (spec.isEmpty()) {
    showStatusMessage(err.isEmpty() ? tr("Cannot start Zig action.") : err, true);
    return;
  }
  emit runBuildCommandRequested(spec, statusLabelForAction(action, QStringLiteral("Zig")), expectedBin);
}

}  // namespace gridlock::ui
