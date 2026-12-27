/**
 * @file ProjectWizard.cpp
 * @brief Split-pane New Project dialog layout, template catalog, path synthesis, and validation.
 */

#include "ProjectWizard.hpp"

#include "../../../core/hpc/gdb/MpiLauncherCommandBuilder.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../utils/FileDialogHelper.hpp"

#include <algorithm>

#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QListWidgetItem>
#include <QScreen>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace gridlock::ui::dialogs {

namespace {

QString resolveInitialBaseProjectsDir() {
  const QString lastDir = core::ConfigManager::instance().lastOpenDir().trimmed();
  if (!lastDir.isEmpty() && QFileInfo(lastDir).isDir() && QFileInfo(lastDir).isWritable()) {
    return QDir::cleanPath(lastDir);
  }
  const QString homeProjects = QDir(QDir::homePath()).filePath(QStringLiteral("Projects"));
  if (QFileInfo(homeProjects).isDir() && QFileInfo(homeProjects).isWritable()) {
    return QDir::cleanPath(homeProjects);
  }
  return QDir::cleanPath(QDir::homePath());
}

}  // namespace

ProjectWizard::ProjectWizard(QWidget *parent) : QDialog(parent) {
  setObjectName(QStringLiteral("NewProjectWizardDialog"));
  setWindowTitle(tr("New Project"));
  int minW = 680, minH = 480;
  int targetW = 1040, targetH = 760;
  if (QGuiApplication::platformName() != QStringLiteral("offscreen")) {
    if (const QScreen *scr = parent ? parent->screen() : QGuiApplication::primaryScreen()) {
      const QRect avail = scr->availableGeometry();
      if (avail.width() > 0 && avail.height() > 0) {
        minW = (std::min)(minW, (std::max)(560, avail.width() - 32));
        minH = (std::min)(minH, (std::max)(420, avail.height() - 32));
        targetW = (std::min)(targetW, (std::max)(minW, avail.width() - 32));
        targetH = (std::min)(targetH, (std::max)(minH, avail.height() - 32));
      }
    }
  }
  setMinimumSize(minW, minH);
  resize(targetW, targetH);

  m_hostToolchain = core::ProjectScaffolder::detectHostToolchain();

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(0);

  auto *splitRow = new QHBoxLayout();
  splitRow->setContentsMargins(0, 0, 0, 0);
  splitRow->setSpacing(0);

  m_templateRail = createTemplateRail(this);
  splitRow->addWidget(m_templateRail, 0);

  m_rightScrollArea = new QScrollArea(this);
  m_rightScrollArea->setObjectName(QStringLiteral("wizardMpiScrollArea"));
  m_rightScrollArea->setWidgetResizable(true);
  m_rightScrollArea->setFrameShape(QFrame::NoFrame);
  m_rightScrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  m_rightScrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

  auto *rightContent = new QWidget(m_rightScrollArea);
  auto *rightLayout = new QVBoxLayout(rightContent);
  rightLayout->setContentsMargins(16, 4, 16, 4);
  rightLayout->setSpacing(4);

  m_templateTitleLabel = new QLabel(rightContent);
  m_templateTitleLabel->setObjectName(QStringLiteral("wizardTemplateTitleLabel"));
  m_templateDescLabel = new QLabel(rightContent);
  m_templateDescLabel->setObjectName(QStringLiteral("wizardTemplateDescLabel"));
  m_templateDescLabel->setWordWrap(true);
  rightLayout->addWidget(m_templateTitleLabel);
  rightLayout->addWidget(m_templateDescLabel);

  rightLayout->addWidget(createWorkspaceSection(rightContent));
  rightLayout->addWidget(createMpiSection(rightContent));
  rightLayout->addWidget(createPreviewSection(rightContent));

  m_workspaceValidationLabel = new QLabel(rightContent);
  m_workspaceValidationLabel->setObjectName(QStringLiteral("wizardWorkspaceValidationLabel"));
  m_workspaceValidationLabel->setWordWrap(true);
  m_workspaceValidationLabel->setVisible(false);
  rightLayout->addWidget(m_workspaceValidationLabel);
  rightLayout->addStretch(1);

  m_rightScrollArea->setWidget(rightContent);
  splitRow->addWidget(m_rightScrollArea, 1);
  rootLayout->addLayout(splitRow, 1);

  auto *footerWrap = new QWidget(this);
  footerWrap->setObjectName(QStringLiteral("wizardFooterWrap"));
  auto *footerLay = new QHBoxLayout(footerWrap);
  footerLay->setContentsMargins(16, 8, 16, 8);
  footerLay->setSpacing(8);

  m_footerButtons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, footerWrap);
  m_footerButtons->setObjectName(QStringLiteral("wizardFooterButtons"));
  m_createBtn = m_footerButtons->button(QDialogButtonBox::Ok);
  if (m_createBtn) {
    m_createBtn->setObjectName(QStringLiteral("wizardCreateProjectBtn"));
    m_createBtn->setText(tr("Create Project"));
    m_createBtn->setCursor(Qt::PointingHandCursor);
    m_createBtn->setDefault(true);
  }
  if (QPushButton *cancelBtn = m_footerButtons->button(QDialogButtonBox::Cancel)) {
    cancelBtn->setObjectName(QStringLiteral("wizardCancelBtn"));
    cancelBtn->setProperty("role", QStringLiteral("secondaryBtn"));
    cancelBtn->setCursor(Qt::PointingHandCursor);
    cancelBtn->setText(tr("Cancel"));
  }
  connect(m_footerButtons, &QDialogButtonBox::accepted, this, [this]() {
    if (validateCurrentPage()) accept();
  });
  connect(m_footerButtons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  footerLay->addWidget(m_footerButtons);
  rootLayout->addWidget(footerWrap, 0);

  reloadCustomTemplates();
  syncSynthesizedWorkspacePath();
  onTemplateSelectionChanged();
  reloadStyle();

  const QString mpiBin = mpiExecutable();
  core::MpiLauncherCommandBuilder::warmCacheAsync(
      mpiBin, this, [this](core::MpiLauncherFamily) { updateMpiPreviewAndLabels(); });

  connect(&core::managers::ThemeManager::instance(), &core::managers::ThemeManager::themeModeChanged,
          this, [this](bool) { reloadStyle(); });
}

void ProjectWizard::showEvent(QShowEvent *event) {
  QDialog::showEvent(event);
  reloadCustomTemplates();
  if (QGuiApplication::platformName() != QStringLiteral("offscreen")) {
    if (QScreen *scr = screen()) {
      const QRect avail = scr->availableGeometry();
      if (avail.width() > 0 && avail.height() > 0) {
        const int maxW = (std::max)(560, avail.width() - 32);
        const int maxH = (std::max)(420, avail.height() - 32);
        if (minimumWidth() > maxW || minimumHeight() > maxH) {
          setMinimumSize((std::min)(minimumWidth(), maxW), (std::min)(minimumHeight(), maxH));
        }
        if (width() > maxW || height() > maxH) {
          resize((std::min)(width(), maxW), (std::min)(height(), maxH));
        }
      }
    }
  }
  if (!m_initialShowDone) {
    m_initialShowDone = true;
    reloadStyle();
    if (m_projectNameEdit) {
      m_projectNameEdit->setFocus(Qt::OtherFocusReason);
      m_projectNameEdit->selectAll();
    }
  }
}

QWidget *ProjectWizard::createTemplateRail(QWidget *parent) {
  auto *rail = new QFrame(parent);
  rail->setObjectName(QStringLiteral("wizardTemplateRail"));
  auto *railLayout = new QVBoxLayout(rail);
  railLayout->setContentsMargins(10, 12, 10, 12);
  railLayout->setSpacing(8);

  auto *hdrLabel = new QLabel(tr("PROJECT TEMPLATES"), rail);
  hdrLabel->setObjectName(QStringLiteral("wizardTemplateRailHeader"));
  railLayout->addWidget(hdrLabel);

  m_templateList = new QListWidget(rail);
  m_templateList->setObjectName(QStringLiteral("wizardTemplateList"));
  m_templateList->setAccessibleName(tr("Project templates list"));
  m_templateList->setSelectionMode(QAbstractItemView::SingleSelection);
  m_templateList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  connect(m_templateList, &QListWidget::currentRowChanged, this, [this](int) {
    onTemplateSelectionChanged();
  });
  railLayout->addWidget(m_templateList, 1);

  m_toolchainSummaryLabel = new QLabel(rail);
  m_toolchainSummaryLabel->setObjectName(QStringLiteral("wizardToolchainSummaryLabel"));
  m_toolchainSummaryLabel->setWordWrap(true);
  const QString cxxStat = m_hostToolchain.mpicxxPath.isEmpty() ? tr("missing") : QFileInfo(m_hostToolchain.mpicxxPath).fileName();
  const QString fortStat = m_hostToolchain.mpifortPath.isEmpty() ? tr("missing") : QFileInfo(m_hostToolchain.mpifortPath).fileName();
  const QString dbgStat = !m_hostToolchain.gdbPath.isEmpty()
                              ? QFileInfo(m_hostToolchain.gdbPath).fileName()
                              : (!m_hostToolchain.lldbDapPath.isEmpty() ? QFileInfo(m_hostToolchain.lldbDapPath).fileName() : tr("missing"));
  m_toolchainSummaryLabel->setText(
      tr("Detected Host Toolchain\nMPI C++: %1 | Fortran: %2\nDebugger: %3")
          .arg(cxxStat, fortStat, dbgStat));
  railLayout->addWidget(m_toolchainSummaryLabel);

  return rail;
}

QWidget *ProjectWizard::createWorkspaceSection(QWidget *parent) {
  auto *group = new QGroupBox(tr("Project Location"), parent);
  auto *form = new QFormLayout(group);
  form->setContentsMargins(10, 6, 10, 6);
  form->setSpacing(4);

  m_projectNameEdit = new QLineEdit(QStringLiteral("mpi_app"), group);
  m_projectNameEdit->setObjectName(QStringLiteral("wizardProjectNameEdit"));
  m_projectNameEdit->setPlaceholderText(tr("e.g., heat_solver_2d"));
  form->addRow(tr("Project Name:"), m_projectNameEdit);

  m_baseLocationEdit = new QLineEdit(resolveInitialBaseProjectsDir(), group);
  m_baseLocationEdit->setObjectName(QStringLiteral("wizardBaseLocationEdit"));
  m_baseBrowseBtn = new QPushButton(tr("Browse..."), group);
  m_baseBrowseBtn->setObjectName(QStringLiteral("wizardBaseBrowseBtn"));
  m_baseBrowseBtn->setProperty("role", QStringLiteral("secondaryBtn"));
  m_baseBrowseBtn->setCursor(Qt::PointingHandCursor);
  connect(m_baseBrowseBtn, &QPushButton::clicked, this, [this]() {
    const QString chosen = FileDialogHelper::getExistingDirectory(
        this, tr("Select Base Projects Directory"), m_baseLocationEdit->text());
    if (!chosen.isEmpty()) {
      m_manualWorkspaceOverride = false;
      m_baseLocationEdit->setText(chosen);
    }
  });
  auto *baseRow = new QHBoxLayout();
  baseRow->setSpacing(6);
  baseRow->addWidget(m_baseLocationEdit, 1);
  baseRow->addWidget(m_baseBrowseBtn);
  form->addRow(tr("Base Location:"), baseRow);

  m_workspaceDirEdit = new QLineEdit(group);
  m_workspaceDirEdit->setObjectName(QStringLiteral("wizardWorkspaceDirEdit"));
  m_workspaceBrowseBtn = new QPushButton(tr("Browse..."), group);
  m_workspaceBrowseBtn->setObjectName(QStringLiteral("wizardWorkspaceBrowseBtn"));
  m_workspaceBrowseBtn->setProperty("role", QStringLiteral("secondaryBtn"));
  m_workspaceBrowseBtn->setCursor(Qt::PointingHandCursor);
  connect(m_workspaceBrowseBtn, &QPushButton::clicked, this, [this]() {
    const QString chosen = FileDialogHelper::getExistingDirectory(
        this, tr("Select Project Directory"), m_workspaceDirEdit->text());
    if (!chosen.isEmpty()) {
      m_manualWorkspaceOverride = true;
      m_workspaceDirEdit->setText(chosen);
      if (!core::ProjectScaffolder::isCreationTemplate(selectedTemplate()) &&
          projectName() == QStringLiteral("mpi_app")) {
        const QString folder = QFileInfo(chosen).fileName();
        if (!folder.isEmpty()) m_projectNameEdit->setText(folder);
      }
    }
  });
  auto *wsRow = new QHBoxLayout();
  wsRow->setSpacing(6);
  wsRow->addWidget(m_workspaceDirEdit, 1);
  wsRow->addWidget(m_workspaceBrowseBtn);
  form->addRow(tr("Target Directory:"), wsRow);

  m_buildSystemCombo = new QComboBox(group);
  m_buildSystemCombo->setObjectName(QStringLiteral("wizardBuildSystemCombo"));
  m_buildSystemCombo->setAccessibleName(tr("Build system selector"));
  form->addRow(tr("Build System:"), m_buildSystemCombo);

  auto *optsCol = new QVBoxLayout();
  optsCol->setSpacing(4);
  m_gitIgnoreCheck = new QCheckBox(tr("Initialize .gitignore"), group);
  m_gitIgnoreCheck->setObjectName(QStringLiteral("wizardGitIgnoreCheck"));
  m_gitIgnoreCheck->setChecked(true);
  m_spackEnvCheck = new QCheckBox(tr("Generate starter Spack environment (spack.yaml)"), group);
  m_spackEnvCheck->setObjectName(QStringLiteral("wizardSpackEnvCheck"));
  m_spackEnvCheck->setAccessibleName(tr("Generate starter Spack environment spack.yaml"));
  m_slurmScriptCheck = new QCheckBox(tr("Generate starter Slurm batch script (job.sbatch)"), group);
  m_slurmScriptCheck->setObjectName(QStringLiteral("wizardSlurmScriptCheck"));
  m_allowNonEmptyCheck = new QCheckBox(tr("Allow non-empty target directory (preserve existing files)"), group);
  m_allowNonEmptyCheck->setObjectName(QStringLiteral("wizardAllowNonEmptyCheck"));
  m_allowNonEmptyCheck->setVisible(false);
  optsCol->addWidget(m_gitIgnoreCheck);
  optsCol->addWidget(m_spackEnvCheck);
  optsCol->addWidget(m_slurmScriptCheck);
  optsCol->addWidget(m_allowNonEmptyCheck);
  form->addRow(QString(), optsCol);

  connect(m_projectNameEdit, &QLineEdit::textChanged, this, [this]() {
    if (!m_manualWorkspaceOverride) syncSynthesizedWorkspacePath();
    updateMpiPreviewAndLabels();
    updateGeneratedFilesPreview();
    validateCurrentPage();
  });
  connect(m_baseLocationEdit, &QLineEdit::textChanged, this, [this]() {
    m_manualWorkspaceOverride = false;
    syncSynthesizedWorkspacePath();
    updateGeneratedFilesPreview();
    validateCurrentPage();
  });
  connect(m_workspaceDirEdit, &QLineEdit::textChanged, this, [this]() {
    if (!m_updatingWorkspacePath) m_manualWorkspaceOverride = true;
    updateGeneratedFilesPreview();
    validateCurrentPage();
  });
  connect(m_buildSystemCombo, &QComboBox::currentIndexChanged, this, [this]() {
    updateMpiPreviewAndLabels();
    updateGeneratedFilesPreview();
    validateCurrentPage();
  });
  for (QCheckBox *chk : {m_gitIgnoreCheck, m_spackEnvCheck, m_slurmScriptCheck, m_allowNonEmptyCheck}) {
    connect(chk, &QCheckBox::toggled, this, [this]() {
      updateGeneratedFilesPreview();
      validateCurrentPage();
    });
  }

  return group;
}

QWidget *ProjectWizard::createPreviewSection(QWidget *parent) {
  auto *group = new QGroupBox(tr("Generated Workspace Files"), parent);
  auto *vbox = new QVBoxLayout(group);
  vbox->setContentsMargins(10, 10, 10, 8);
  vbox->setSpacing(4);

  m_filesPreviewEdit = new QPlainTextEdit(group);
  m_filesPreviewEdit->setObjectName(QStringLiteral("wizardFilesPreviewEdit"));
  m_filesPreviewEdit->setReadOnly(true);
  m_filesPreviewEdit->setMinimumHeight(64);
  m_filesPreviewEdit->setMaximumHeight(78);
  vbox->addWidget(m_filesPreviewEdit);
  return group;
}

void ProjectWizard::reloadCustomTemplates() {
  const auto prevTmpl = selectedTemplate();
  const QString prevCustomId = selectedCustomTemplateId();

  const auto report = core::CustomProjectTemplateLoader::loadTemplatesFromDirectory();
  m_customTemplates = report.templates;
  m_customTemplateWarnings = report.warnings;
  populateTemplateList();

  if (prevTmpl == core::ProjectTemplateId::Custom && !prevCustomId.isEmpty()) {
    setSelectedCustomTemplate(prevCustomId);
  } else {
    setSelectedTemplate(prevTmpl);
  }
  onTemplateSelectionChanged();
}

void ProjectWizard::populateTemplateList() {
  if (!m_templateList) return;
  QSignalBlocker blocker(m_templateList);
  m_templateList->clear();

  const QList<core::ProjectTemplateId> templates = {
      core::ProjectTemplateId::MpiCpp,
      core::ProjectTemplateId::MpiC,
      core::ProjectTemplateId::MpiOpenMpCpp,
      core::ProjectTemplateId::MpiFortran,
      core::ProjectTemplateId::Cpp23,
      core::ProjectTemplateId::FortranFpm,
      core::ProjectTemplateId::RustCargo,
      core::ProjectTemplateId::OdinApp,
      core::ProjectTemplateId::ZigApp,
      core::ProjectTemplateId::AsmX86_64,
      core::ProjectTemplateId::AsmArm64,
      core::ProjectTemplateId::ImportExisting,
      core::ProjectTemplateId::ExistingBinarySlurm,
  };

  for (const auto id : templates) {
    const bool ready = m_hostToolchain.hasCompilerForTemplate(id);
    const QString badge = core::ProjectScaffolder::isCreationTemplate(id)
                              ? (ready ? tr("[Ready]") : tr("[Compiler not on PATH]"))
                              : tr("[Import]");
    auto *item = new QListWidgetItem(
        QStringLiteral("%1\n%2").arg(core::ProjectScaffolder::templateDisplayName(id), badge),
        m_templateList);
    item->setData(Qt::UserRole, static_cast<int>(id));
    item->setToolTip(core::ProjectScaffolder::templateDescription(id));
  }

  for (const auto &tmpl : m_customTemplates) {
    const QString fmtLabel =
        (tmpl.format == core::CustomTemplateFormat::Lua) ? QStringLiteral("Lua") : QStringLiteral("TOML");
    const QString cat = tmpl.category.trimmed().isEmpty() ? QStringLiteral("Custom") : tmpl.category.trimmed();
    const QString badge = tr("[%1 | %2]").arg(cat, fmtLabel);
    auto *item = new QListWidgetItem(QStringLiteral("%1\n%2").arg(tmpl.name, badge), m_templateList);
    item->setData(Qt::UserRole, static_cast<int>(core::ProjectTemplateId::Custom));
    item->setData(Qt::UserRole + 1, tmpl.id);
    const QString tip = tmpl.description.isEmpty()
                            ? tr("Custom %1 template (%2)").arg(fmtLabel, tmpl.sourceFilePath)
                            : tmpl.description;
    item->setToolTip(tip);
  }
  m_templateList->setCurrentRow(0);
}

void ProjectWizard::populateBuildSystemOptions(core::ProjectTemplateId tmpl) {
  if (!m_buildSystemCombo) return;
  const auto supported = core::ProjectScaffolder::supportedBuildSystemsForTemplate(tmpl);
  const auto defKind = core::ProjectScaffolder::defaultBuildSystemForTemplate(tmpl);
  const bool hadPrevious = (m_buildSystemCombo->count() > 0);
  const auto prevKind = selectedBuildSystem();

  QSignalBlocker blocker(m_buildSystemCombo);
  m_buildSystemCombo->clear();
  for (const auto bs : supported) {
    m_buildSystemCombo->addItem(core::ProjectScaffolder::buildSystemDisplayName(bs),
                                static_cast<int>(bs));
  }
  const int defIdx = m_buildSystemCombo->findData(static_cast<int>(defKind));
  const int prevIdx = hadPrevious ? m_buildSystemCombo->findData(static_cast<int>(prevKind)) : -1;
  // Prefer the template's own default when switching into specialized-default templates (FPM/Cargo/Odin/Zig/ASM).
  const bool preferTemplateDefault =
      (defKind == core::BuildSystemKind::Fpm || defKind == core::BuildSystemKind::Cargo ||
       defKind == core::BuildSystemKind::Odin || defKind == core::BuildSystemKind::Zig ||
       defKind == core::BuildSystemKind::Make);
  if (preferTemplateDefault && defIdx >= 0) {
    m_buildSystemCombo->setCurrentIndex(defIdx);
  } else if (prevIdx >= 0) {
    m_buildSystemCombo->setCurrentIndex(prevIdx);
  } else if (defIdx >= 0) {
    m_buildSystemCombo->setCurrentIndex(defIdx);
  } else if (m_buildSystemCombo->count() > 0) {
    m_buildSystemCombo->setCurrentIndex(0);
  }
}

void ProjectWizard::onTemplateSelectionChanged() {
  const auto tmpl = selectedTemplate();
  const bool creation = core::ProjectScaffolder::isCreationTemplate(tmpl);
  const bool isCustom = (tmpl == core::ProjectTemplateId::Custom);
  populateBuildSystemOptions(tmpl);

  if (isCustom) {
    const QString cid = selectedCustomTemplateId();
    const core::CustomProjectTemplate *found = nullptr;
    for (const auto &entry : m_customTemplates) {
      if (entry.id == cid) {
        found = &entry;
        break;
      }
    }
    if (m_templateTitleLabel) {
      m_templateTitleLabel->setText(found ? found->name : core::ProjectScaffolder::templateDisplayName(tmpl));
    }
    if (m_templateDescLabel) {
      const QString desc = (found && !found->description.isEmpty())
                               ? found->description
                               : core::ProjectScaffolder::templateDescription(tmpl);
      m_templateDescLabel->setText(desc);
    }
  } else {
    if (m_templateTitleLabel) {
      m_templateTitleLabel->setText(core::ProjectScaffolder::templateDisplayName(tmpl));
    }
    if (m_templateDescLabel) {
      m_templateDescLabel->setText(core::ProjectScaffolder::templateDescription(tmpl));
    }
  }
  if (m_buildSystemCombo) m_buildSystemCombo->setEnabled(creation && !isCustom);
  if (m_gitIgnoreCheck) m_gitIgnoreCheck->setEnabled(creation);
  if (m_slurmScriptCheck && tmpl == core::ProjectTemplateId::ExistingBinarySlurm) {
    m_slurmScriptCheck->setChecked(true);
  }
  updateMpiPreviewAndLabels();
  updateGeneratedFilesPreview();
  validateCurrentPage();
}

void ProjectWizard::syncSynthesizedWorkspacePath() {
  if (!m_workspaceDirEdit || !m_baseLocationEdit) return;
  const QString base = m_baseLocationEdit->text().trimmed();
  const QString folder = core::ProjectScaffolder::sanitizeTargetIdentifier(projectName());
  m_updatingWorkspacePath = true;
  m_workspaceDirEdit->setText(base.isEmpty() ? folder : QDir(base).filePath(folder));
  m_updatingWorkspacePath = false;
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
  const QStringList missing = m_hostToolchain.missingToolsFor(spec.templateId, spec.buildSystem);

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
      m_workspaceValidationLabel->setStyleSheet(
          QStringLiteral("background: %1; color: %2; border: 1px solid %2; border-radius: 3px; padding: 6px 8px; font-size: %3pt; font-weight: 600;")
              .arg(pal.errorBgHex, pal.errorHex, uiPt));
      m_workspaceValidationLabel->setText(err);
      m_workspaceValidationLabel->setVisible(true);
    } else if (!warn.isEmpty() || !missing.isEmpty() || !m_customTemplateWarnings.isEmpty()) {
      QStringList notices;
      if (!warn.isEmpty()) notices << warn;
      if (!missing.isEmpty()) {
        notices << tr("Note: Host tool(s) not detected on PATH (%1). Project files will still be created.")
                       .arg(missing.join(QStringLiteral(", ")));
      }
      if (!m_customTemplateWarnings.isEmpty()) {
        notices << tr("Custom template warning: %1").arg(m_customTemplateWarnings.first());
      }
      m_workspaceValidationLabel->setStyleSheet(
          QStringLiteral("background: %1; color: %2; border: 1px solid %2; border-radius: 3px; padding: 6px 8px; font-size: %3pt;")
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
  return spec;
}

core::ProjectTemplateId ProjectWizard::selectedTemplate() const {
  if (!m_templateList || !m_templateList->currentItem()) return core::ProjectTemplateId::MpiCpp;
  return static_cast<core::ProjectTemplateId>(m_templateList->currentItem()->data(Qt::UserRole).toInt());
}

void ProjectWizard::setSelectedTemplate(core::ProjectTemplateId id) {
  if (!m_templateList) return;
  for (int i = 0; i < m_templateList->count(); ++i) {
    if (m_templateList->item(i)->data(Qt::UserRole).toInt() == static_cast<int>(id)) {
      m_templateList->setCurrentRow(i);
      return;
    }
  }
}

QString ProjectWizard::selectedCustomTemplateId() const {
  if (!m_templateList || !m_templateList->currentItem()) return QString();
  if (selectedTemplate() != core::ProjectTemplateId::Custom) return QString();
  return m_templateList->currentItem()->data(Qt::UserRole + 1).toString();
}

void ProjectWizard::setSelectedCustomTemplate(const QString &customId) {
  if (!m_templateList || customId.trimmed().isEmpty()) return;
  const QString target = customId.trimmed();
  for (int i = 0; i < m_templateList->count(); ++i) {
    auto *item = m_templateList->item(i);
    if (item->data(Qt::UserRole).toInt() == static_cast<int>(core::ProjectTemplateId::Custom) &&
        item->data(Qt::UserRole + 1).toString() == target) {
      m_templateList->setCurrentRow(i);
      return;
    }
  }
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

}  // namespace gridlock::ui::dialogs
