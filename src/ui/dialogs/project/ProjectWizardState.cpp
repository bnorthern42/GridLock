/**
 * @file ProjectWizardState.cpp
 * @brief Step navigation, path synthesis, toolchain prerequisite pills, inline validation,
 *        file preview, scaffoldSpec assembly, and accessors for ProjectWizard.
 */

#include "ProjectWizard.hpp"
#include "ProjectWizardRunEnvWidget.hpp"

#include "../../../core/managers/ThemeManager.hpp"
#include "../../mainwindow/MainWindowDocCaptureHelpers.hpp"

#include <algorithm>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QStyle>

namespace gridlock::ui::dialogs {

namespace {

QString requiredToolsSummaryForTemplate(core::ProjectTemplateId tmpl, core::BuildSystemKind bs) {
  QStringList tools;
  switch (tmpl) {
    case core::ProjectTemplateId::MpiCpp:
    case core::ProjectTemplateId::MpiOpenMpCpp:
      tools << QStringLiteral("mpicxx");
      break;
    case core::ProjectTemplateId::MpiC:
    case core::ProjectTemplateId::MpiOpenMpC:
      tools << QStringLiteral("mpicc");
      break;
    case core::ProjectTemplateId::MpiFortran:
    case core::ProjectTemplateId::MpiOpenMpFortran:
      tools << QStringLiteral("mpifort");
      break;
    case core::ProjectTemplateId::Cpp23:
    case core::ProjectTemplateId::OpenMpCpp:
    case core::ProjectTemplateId::PthreadsCpp:
      tools << QStringLiteral("c++");
      break;
    case core::ProjectTemplateId::CApp:
    case core::ProjectTemplateId::OpenMpC:
    case core::ProjectTemplateId::PthreadsC:
      tools << QStringLiteral("cc");
      break;
    case core::ProjectTemplateId::FortranFpm:
    case core::ProjectTemplateId::OpenMpFortran:
      tools << QStringLiteral("gfortran");
      break;
    case core::ProjectTemplateId::RustCargo:
      tools << QStringLiteral("cargo");
      break;
    case core::ProjectTemplateId::OdinApp:
      tools << QStringLiteral("odin");
      break;
    case core::ProjectTemplateId::ZigApp:
      tools << QStringLiteral("zig");
      break;
    case core::ProjectTemplateId::AsmX86_64:
      tools << QStringLiteral("cc/as");
      break;
    case core::ProjectTemplateId::AsmArm64:
      tools << QStringLiteral("aarch64-cc");
      break;
    case core::ProjectTemplateId::ImportExisting:
    case core::ProjectTemplateId::ExistingBinarySlurm:
    case core::ProjectTemplateId::Custom:
      break;
  }
  if (core::ProjectScaffolder::isCreationTemplate(tmpl) && tmpl != core::ProjectTemplateId::Custom) {
    const QString bsKey = core::ProjectScaffolder::buildSystemKey(bs);
    if (!bsKey.isEmpty() && bsKey != QLatin1String("single_file") && bsKey != QLatin1String("generic_script") &&
        !tools.contains(bsKey)) {
      tools.prepend(bsKey);
    }
  }
  return tools.join(QStringLiteral(", "));
}

void applyPrereqPillStyle(QLabel *pill, const QString &text, const QString &bg, const QString &fg, const QString &bdr) {
  if (!pill) return;
  const double baseUiPt = core::ThemeManager::uiFont().pointSizeF() > 0.0
                              ? core::ThemeManager::uiFont().pointSizeF()
                              : 9.0;
  pill->setText(text);
  pill->setStyleSheet(
      QStringLiteral("QLabel { background-color: %1; color: %2; border: 1px solid %3; "
                     "border-radius: 10px; padding: 2px 10px; font-size: %4pt; font-weight: 500; }")
          .arg(bg, fg, bdr, QString::number((std::max)(8.0, baseUiPt - 0.5), 'f', 1)));
}

}  // namespace

int ProjectWizard::currentStepIndex() const {
  return m_stepStack ? m_stepStack->currentIndex() : 0;
}

void ProjectWizard::setCurrentStepIndex(int index) {
  if (!m_stepStack) return;
  int clamped = std::clamp(index, 0, 2);
  if (clamped == 1 && !hasLanguageRuntimeStep()) {
    clamped = (currentStepIndex() >= 2) ? 0 : 2;
  }
  m_stepStack->setCurrentIndex(clamped);
  updateStepChrome();
  if (clamped == 2 && m_projectNameEdit) {
    m_projectNameEdit->setFocus(Qt::OtherFocusReason);
    m_projectNameEdit->selectAll();
  } else if (clamped == 1 && m_languageCombo && m_languageCombo->isEnabled()) {
    m_languageCombo->setFocus(Qt::OtherFocusReason);
  }
}

void ProjectWizard::goToNextStep() {
  const int cur = currentStepIndex();
  if (cur == 0) {
    setCurrentStepIndex(hasLanguageRuntimeStep() ? 1 : 2);
  } else if (cur == 1) {
    setCurrentStepIndex(2);
  }
}

void ProjectWizard::goToPreviousStep() {
  const int cur = currentStepIndex();
  if (cur == 2) {
    setCurrentStepIndex(hasLanguageRuntimeStep() ? 1 : 0);
  } else if (cur == 1) {
    setCurrentStepIndex(0);
  }
}

void ProjectWizard::updateStepChrome() {
  const int cur = currentStepIndex();
  const bool hasStep2 = hasLanguageRuntimeStep();

  for (int i = 0; i < 3; ++i) {
    QPushButton *btn = m_stepButtons[static_cast<std::size_t>(i)];
    if (!btn) continue;
    const bool enabled = (i != 1) || hasStep2;
    btn->setEnabled(enabled);
    QString state = QStringLiteral("pending");
    if (!enabled) {
      state = QStringLiteral("skipped");
    } else if (i == cur) {
      state = QStringLiteral("active");
    } else if (i < cur) {
      state = QStringLiteral("done");
    }
    btn->setProperty("stepState", state);
    if (btn->style()) {
      btn->style()->unpolish(btn);
      btn->style()->polish(btn);
    }
    btn->update();
  }

  if (m_backBtn) m_backBtn->setVisible(cur > 0);
  if (m_nextBtn) {
    m_nextBtn->setVisible(cur < 2);
    m_nextBtn->setDefault(cur < 2);
  }
  if (m_createBtn) {
    m_createBtn->setVisible(cur == 2);
    m_createBtn->setDefault(cur == 2);
  }
}

void ProjectWizard::syncSynthesizedWorkspacePath() {
  if (!m_workspaceDirEdit || !m_baseLocationEdit) return;
  const QString base = m_baseLocationEdit->text().trimmed();
  const QString folder = core::ProjectScaffolder::sanitizeTargetIdentifier(projectName());
  m_updatingWorkspacePath = true;
  m_workspaceDirEdit->setText(base.isEmpty() ? folder : QDir(base).filePath(folder));
  m_updatingWorkspacePath = false;
  updateResolvedPathLabel();
}

void ProjectWizard::updateResolvedPathLabel() {
  if (!m_resolvedPathLabel) return;
  const QString resolved = projectRoot().trimmed();
  m_resolvedPathLabel->setText(
      resolved.isEmpty() ? tr("Project directory: (enter a project name)")
                         : tr("Project directory: %1").arg(resolved));
}

void ProjectWizard::updateToolchainPrereqPill() {
  const auto tmpl = selectedTemplate();
  const auto bs = selectedBuildSystem();
  const auto pal = core::ThemeManager::activePalette();
  const QStringList missing = m_hostToolchain.missingToolsFor(tmpl, bs);
  const QString req = requiredToolsSummaryForTemplate(tmpl, bs);

  QString text;
  QString fg = pal.mutedTextHex;
  QString bg = pal.surfaceHex;
  QString bdr = pal.borderHex;

  if (!core::ProjectScaffolder::isCreationTemplate(tmpl)) {
    text = tr("Import mode (existing source or executable)");
  } else if (missing.isEmpty()) {
    text = req.isEmpty() ? tr("Toolchain ready") : tr("Requires: %1 (detected)").arg(req);
    fg = pal.successHex;
    bg = pal.successBgHex.isEmpty() ? pal.surfaceHex : pal.successBgHex;
    bdr = pal.successHex;
  } else {
    text = tr("Not on PATH: %1 (files will still be created)").arg(missing.join(QStringLiteral(", ")));
    fg = pal.warningHex;
    bg = pal.warningBgHex.isEmpty() ? pal.surfaceHex : pal.warningBgHex;
    bdr = pal.warningHex;
  }
  applyPrereqPillStyle(m_toolchainPrereqPill, text, bg, fg, bdr);
  applyPrereqPillStyle(m_page2PrereqPill, text, bg, fg, bdr);
}

void ProjectWizard::updateAdvancedSummaryLabel() {
  if (!m_advancedOptionsToggleBtn) return;
  const bool open = m_advancedOptionsToggleBtn->isChecked();
  QStringList parts;
  if (m_gitIgnoreCheck && m_gitIgnoreCheck->isEnabled() && m_gitIgnoreCheck->isChecked()) {
    parts << QStringLiteral(".gitignore");
  }
  if (m_spackEnvCheck && m_spackEnvCheck->isChecked()) parts << QStringLiteral("Spack");
  if (m_slurmScriptCheck && m_slurmScriptCheck->isChecked()) parts << QStringLiteral("Slurm");
  const int fileCount = core::ProjectScaffolder::generatedFilePreview(scaffoldSpec()).size();
  if (fileCount > 0) parts << tr("%1 files").arg(fileCount);

  const QString summary = parts.isEmpty() ? QString() : (QStringLiteral("   -   ") + parts.join(QStringLiteral(" · ")));
  m_advancedOptionsToggleBtn->setText(
      open ? tr("▾ Advanced Options")
           : tr("▸ Advanced Options%1").arg(summary));
}

void ProjectWizard::updateGeneratedFilesPreview() {
  if (!m_filesPreviewEdit) return;
  const auto spec = scaffoldSpec();
  const auto files = core::ProjectScaffolder::generatedFilePreview(spec);
  QStringList lines;
  lines.reserve(files.size());
  for (const auto &f : files) {
    const qsizetype lineCount = f.content.count(QLatin1Char('\n'));
    lines.append(tr("  %1  (%2 lines)").arg(f.relativePath).arg(std::max<qsizetype>(1, lineCount)));
  }
  m_filesPreviewEdit->setPlainText(lines.join(QLatin1Char('\n')));
}

bool ProjectWizard::validateCurrentPage() {
  const auto spec = scaffoldSpec();
  QString err;
  QString warn;
  const bool valid = core::ProjectScaffolder::validateSpec(spec, &err, &warn);

  if (m_allowNonEmptyCheck) {
    const QFileInfo rootFi(spec.projectRootDir.trimmed());
    const bool showNonEmpty = core::ProjectScaffolder::isCreationTemplate(spec.templateId) &&
                              rootFi.exists() && rootFi.isDir() &&
                              !QDir(rootFi.absoluteFilePath()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty();
    m_allowNonEmptyCheck->setVisible(showNonEmpty);
  }

  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  const QString uiPt = QString::number((std::max)(8.0, uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0), 'f', 1);
  if (m_workspaceValidationLabel) {
    if (!valid) {
      const QString prefixed = err.startsWith(QLatin1String("Error:"), Qt::CaseInsensitive)
                                   ? err
                                   : tr("Error: %1").arg(err);
      m_workspaceValidationLabel->setStyleSheet(
          QStringLiteral("background: %1; color: %2; border: 1px solid %2; border-radius: 4px; "
                         "padding: 6px 10px; font-size: %3pt; font-weight: 600;")
              .arg(pal.errorBgHex, pal.errorHex, uiPt));
      m_workspaceValidationLabel->setText(prefixed);
      m_workspaceValidationLabel->setVisible(true);
    } else if (!warn.isEmpty() || !m_customTemplateWarnings.isEmpty()) {
      QStringList notices;
      if (!warn.isEmpty()) {
        notices << (warn.startsWith(QLatin1String("Warning:"), Qt::CaseInsensitive)
                        ? warn
                        : tr("Warning: %1").arg(warn));
      }
      if (!m_customTemplateWarnings.isEmpty()) {
        notices << tr("Warning: Custom template: %1").arg(m_customTemplateWarnings.first());
      }
      m_workspaceValidationLabel->setStyleSheet(
          QStringLiteral("background: %1; color: %2; border: 1px solid %2; border-radius: 4px; "
                         "padding: 6px 10px; font-size: %3pt;")
              .arg(pal.warningBgHex, pal.warningHex, uiPt));
      m_workspaceValidationLabel->setText(notices.join(QLatin1Char('\n')));
      m_workspaceValidationLabel->setVisible(true);
    } else {
      m_workspaceValidationLabel->clear();
      m_workspaceValidationLabel->setVisible(false);
    }
  }
  if (m_createBtn) m_createBtn->setEnabled(valid);
  return valid;
}

core::ProjectScaffoldSpec ProjectWizard::scaffoldSpec() const {
  core::ProjectScaffoldSpec spec;
  spec.templateId = selectedTemplate();
  spec.buildSystem = selectedBuildSystem();
  spec.languageStandard = selectedLanguageStandard();
  spec.projectName = projectName();
  spec.projectRootDir = projectRoot().trimmed();
  spec.targetBinaryPath = targetBinary().trimmed();
  spec.targetArguments = executableArguments().trimmed();
  spec.mpiLauncher = mpiExecutable();
  spec.mpiLauncherFamily = mpiLauncherFamily();
  spec.mpiExtraFlags = mpiExtraFlags();
  spec.mpiRanks = ranks();
  spec.createGitIgnore = m_gitIgnoreCheck && m_gitIgnoreCheck->isChecked();
  spec.generateSpackEnvironment = m_spackEnvCheck && m_spackEnvCheck->isChecked();
  spec.generateSlurmBatchScript = m_slurmScriptCheck && m_slurmScriptCheck->isChecked();
  spec.allowNonEmptyDir = m_allowNonEmptyCheck && m_allowNonEmptyCheck->isChecked();
  if (spec.templateId == core::ProjectTemplateId::Custom) {
    spec.customTemplateId = selectedCustomTemplateId();
  }
  if (m_runEnvWidget) {
    m_runEnvWidget->applyToSpec(spec);
  }
  return spec;
}

core::ProjectRunEnvironment ProjectWizard::selectedRunEnvironment() const {
  return m_runEnvWidget ? m_runEnvWidget->runEnvironment() : core::ProjectRunEnvironment::LocalHost;
}

void ProjectWizard::setSelectedRunEnvironment(core::ProjectRunEnvironment env) {
  if (m_runEnvWidget) m_runEnvWidget->setRunEnvironment(env);
}

QString ProjectWizard::selectedLanguage() const {
  if (!m_languageCombo || m_languageCombo->count() == 0) return {};
  return m_languageCombo->currentData().toString();
}

void ProjectWizard::setSelectedLanguage(const QString &langKey) {
  if (!m_languageCombo) return;
  const int idx = m_languageCombo->findData(langKey.trimmed().toLower());
  if (idx >= 0) m_languageCombo->setCurrentIndex(idx);
}

QString ProjectWizard::selectedParallelModel() const {
  if (!m_parallelModelCombo || m_parallelModelCombo->count() == 0) return {};
  return m_parallelModelCombo->currentData().toString();
}

void ProjectWizard::setSelectedParallelModel(const QString &modelKey) {
  if (!m_parallelModelCombo) return;
  const int idx = m_parallelModelCombo->findData(modelKey.trimmed().toLower());
  if (idx >= 0) m_parallelModelCombo->setCurrentIndex(idx);
}

core::BuildSystemKind ProjectWizard::selectedBuildSystem() const {
  if (!m_buildSystemCombo) return core::BuildSystemKind::CMake;
  return static_cast<core::BuildSystemKind>(m_buildSystemCombo->currentData().toInt());
}

void ProjectWizard::setSelectedBuildSystem(core::BuildSystemKind kind) {
  if (!m_buildSystemCombo) return;
  const int idx = m_buildSystemCombo->findData(static_cast<int>(kind));
  if (idx >= 0) m_buildSystemCombo->setCurrentIndex(idx);
}

QString ProjectWizard::selectedLanguageStandard() const {
  if (!m_languageStandardCombo || m_languageStandardCombo->count() == 0) return {};
  return m_languageStandardCombo->currentData().toString();
}

void ProjectWizard::setSelectedLanguageStandard(const QString &stdKey) {
  if (!m_languageStandardCombo) return;
  const int idx = m_languageStandardCombo->findData(stdKey.trimmed().toLower());
  if (idx >= 0) m_languageStandardCombo->setCurrentIndex(idx);
}

QString ProjectWizard::projectName() const {
  return m_projectNameEdit ? m_projectNameEdit->text().trimmed() : QString();
}

QString ProjectWizard::baseLocation() const {
  return m_baseLocationEdit ? m_baseLocationEdit->text().trimmed() : QString();
}

QString ProjectWizard::projectRoot() const {
  return m_workspaceDirEdit ? m_workspaceDirEdit->text() : QString();
}

QString ProjectWizard::targetBinary() const {
  return m_targetExecEdit ? m_targetExecEdit->text() : QString();
}

QString ProjectWizard::executableArguments() const {
  return m_execArgsEdit ? m_execArgsEdit->text() : QString();
}

int ProjectWizard::ranks() const {
  if (!core::ProjectScaffolder::templateUsesMpi(selectedTemplate())) return 1;
  return m_ranksBox ? m_ranksBox->value() : 1;
}

bool ProjectWizard::captureDocumentationPreviews(const QString &outputDir, const QString &fileSuffix) {
  QDir outDir(outputDir);
  if (!outDir.exists() && !outDir.mkpath(QStringLiteral("."))) return false;

  const auto pal = core::managers::ThemeManager::activePalette();
  const QColor canvasBg(pal.canvasHex);
  const QColor accent(pal.accentHex);
  const bool isDark = pal.isDark;

  auto saveShot = [&](ProjectWizard &wiz, const QString &baseName) -> bool {
    QApplication::processEvents();
    const QString path = outDir.filePath(baseName + fileSuffix + QStringLiteral(".png"));
    return doc_capture::frameStandaloneDialogHiDpi(wiz.grab(), canvasBg, accent, isDark, 1800)
        .save(path, "PNG", 88);
  };

  ProjectWizard wiz;
  wiz.resize(1040, 760);
  const QString demoBase = QDir(QDir::tempPath()).filePath(QStringLiteral("gridlock_projects"));
  if (auto *baseEdit = wiz.findChild<QLineEdit *>(QStringLiteral("wizardBaseLocationEdit"))) {
    baseEdit->setText(demoBase);
  }
  if (auto *nameEdit = wiz.findChild<QLineEdit *>(QStringLiteral("wizardProjectNameEdit"))) {
    nameEdit->setText(QStringLiteral("heat_solver_2d"));
  }
  if (auto *ranksSpin = wiz.findChild<QSpinBox *>(QStringLiteral("wizardRanksSpin"))) {
    ranksSpin->setValue(4);
  }
  wiz.setSelectedTemplate(core::ProjectTemplateId::MpiOpenMpCpp);
  wiz.setSelectedLanguageStandard(QStringLiteral("c++23"));
  wiz.setSelectedBuildSystem(core::BuildSystemKind::CMake);
  wiz.setCurrentStepIndex(0);
  wiz.show();
  QApplication::processEvents();
  if (!saveShot(wiz, QStringLiteral("new_project_dialog"))) {
    wiz.close();
    return false;
  }

  wiz.setCurrentStepIndex(1);
  if (!saveShot(wiz, QStringLiteral("new_project_wizard_step2"))) {
    wiz.close();
    return false;
  }

  wiz.setCurrentStepIndex(2);
  if (auto *nameEdit = wiz.findChild<QLineEdit *>(QStringLiteral("wizardProjectNameEdit"))) {
    nameEdit->deselect();
  }
  if (!saveShot(wiz, QStringLiteral("new_project_wizard_step3"))) {
    wiz.close();
    return false;
  }

  if (auto *advToggle = wiz.findChild<QPushButton *>(QStringLiteral("wizardAdvancedOptionsToggleBtn"))) {
    if (!advToggle->isChecked()) advToggle->click();
  }
  const bool ok = saveShot(wiz, QStringLiteral("new_project_wizard_step3_advanced"));
  wiz.close();
  return ok;
}

}  // namespace gridlock::ui::dialogs
