/**
 * @file ProjectWizardTemplates.cpp
 * @brief Project-type catalog, Step 2 Language/Parallel/Standard/Build-System resolution,
 *        search filtering, prerequisite pills, inline validation, and spec assembly.
 */

#include "ProjectWizard.hpp"
#include "ProjectWizardIcons.hpp"
#include "ProjectWizardRunEnvWidget.hpp"

#include "../../../core/managers/ThemeManager.hpp"

#include <algorithm>

#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QLayout>
#include <QListWidgetItem>
#include <QSignalBlocker>

namespace gridlock::ui::dialogs {

namespace {

constexpr int kRoleProjectType = Qt::UserRole;
constexpr int kRoleCustomId = Qt::UserRole + 1;
constexpr int kRoleIsCategoryHeader = Qt::UserRole + 2;
constexpr int kRoleSearchBlob = Qt::UserRole + 3;

QIcon iconForProjectType(int typeInt, const core::managers::ThemeManager::ThemePalette &pal) {
  const bool dark = pal.isDark;
  switch (typeInt) {
    case 0:  // HpcParallel
      return makeProjectWizardBadgeIcon(QStringLiteral("HP"), QColor(pal.accentHex), pal);
    case 1:  // CppOrC
      return makeProjectWizardBadgeIcon(QStringLiteral("C+"), QColor(pal.accentHex), pal);
    case 2:  // Fortran
      return makeProjectWizardBadgeIcon(QStringLiteral("F9"), QColor(pal.infoHex), pal);
    case 3:  // Assembly
      return makeProjectWizardBadgeIcon(QStringLiteral("AS"), QColor(pal.successHex), pal);
    case 4:  // Rust
      return makeProjectWizardBadgeIcon(QStringLiteral("RS"), dark ? QColor(0xEA, 0x58, 0x0C) : QColor(0xC2, 0x41, 0x0C), pal);
    case 5:  // Odin
      return makeProjectWizardBadgeIcon(QStringLiteral("OD"), dark ? QColor(0x02, 0x84, 0xC7) : QColor(0x03, 0x69, 0xA1), pal);
    case 6:  // Zig
      return makeProjectWizardBadgeIcon(QStringLiteral("ZG"), QColor(pal.warningHex), pal);
    case 7:  // ImportExisting
      return makeProjectWizardBadgeIcon(QStringLiteral("IN"), QColor(pal.mutedTextHex), pal);
    case 8:  // ExistingBinarySlurm
      return makeProjectWizardBadgeIcon(QStringLiteral("SL"), QColor(pal.mutedTextHex), pal);
    default:  // Custom
      return makeProjectWizardBadgeIcon(QStringLiteral("CT"), dark ? QColor(0xA8, 0x55, 0xF7) : QColor(0x7E, 0x22, 0xCE), pal);
  }
}

}  // namespace

bool ProjectWizard::isCategoryHeaderItem(const QListWidgetItem *item) noexcept {
  return item && item->data(kRoleIsCategoryHeader).toBool();
}

ProjectWizard::WizardProjectType ProjectWizard::selectedProjectType() const {
  if (!m_templateList || !m_templateList->currentItem() || isCategoryHeaderItem(m_templateList->currentItem())) {
    return WizardProjectType::HpcParallel;
  }
  return static_cast<WizardProjectType>(m_templateList->currentItem()->data(kRoleProjectType).toInt());
}

bool ProjectWizard::hasLanguageRuntimeStep() const {
  const auto type = selectedProjectType();
  return type != WizardProjectType::ImportExisting &&
         type != WizardProjectType::ExistingBinarySlurm &&
         type != WizardProjectType::Custom;
}

void ProjectWizard::reloadCustomTemplates() {
  const bool hadItems = (m_templateList && m_templateList->count() > 0);
  const auto prevTmpl = hadItems ? selectedTemplate() : core::ProjectTemplateId::MpiCpp;
  const QString prevCustomId = hadItems ? selectedCustomTemplateId() : QString();

  const auto report = core::CustomProjectTemplateLoader::loadTemplatesFromDirectory();
  m_customTemplates = report.templates;
  m_customTemplateWarnings = report.warnings;
  populateTemplateList();

  if (hadItems) {
    if (prevTmpl == core::ProjectTemplateId::Custom && !prevCustomId.isEmpty()) {
      setSelectedCustomTemplate(prevCustomId);
    } else {
      setSelectedTemplate(prevTmpl);
    }
  }
  if (m_templateSearchEdit && !m_templateSearchEdit->text().trimmed().isEmpty()) {
    filterTemplateList(m_templateSearchEdit->text());
  }
}

void ProjectWizard::populateTemplateList() {
  if (!m_templateList) return;
  QSignalBlocker blocker(m_templateList);
  m_templateList->clear();

  const auto pal = core::ThemeManager::activePalette();
  const QFont uiF = core::ThemeManager::uiFont();
  QFont hdrFont = uiF;
  hdrFont.setPointSizeF((std::max)(8.0, (uiF.pointSizeF() > 0.0 ? uiF.pointSizeF() : 9.0) - 1.0));
  hdrFont.setWeight(QFont::DemiBold);

  struct TypeEntry {
    WizardProjectType type;
    QString title;
    QString tooltip;
    QString keywords;
  };
  struct GroupSpec {
    QString title;
    QList<TypeEntry> entries;
  };
  const QList<GroupSpec> groups = {
      {tr("PARALLEL & HPC"),
       {{WizardProjectType::HpcParallel,
         tr("HPC / Parallel Application"),
         tr("Parallel C++, C, or Fortran project with MPI, OpenMP, Pthreads, or Hybrid MPI + OpenMP."),
         QStringLiteral("hpc parallel mpi openmp pthreads hybrid c++ c fortran cluster slurm")}}},
      {tr("APPLICATIONS"),
       {{WizardProjectType::CppOrC,
         tr("C / C++ Application"),
         tr("Native C++ or C application with selectable language standard and build system."),
         QStringLiteral("c c++ cpp native application serial openmp pthreads cmake meson bazel make")},
        {WizardProjectType::Fortran,
         tr("Fortran Application"),
         tr("Standalone or parallel Fortran application supporting FPM, CMake, Meson, and Make."),
         QStringLiteral("fortran fpm f90 f2008 f2018 scientific")},
        {WizardProjectType::Assembly,
         tr("Assembly"),
         tr("Debuggable x86-64 or ARM64 (AArch64) GNU Assembly starter."),
         QStringLiteral("assembly asm gas x86-64 x86_64 arm64 aarch64 registers")}}},
      {tr("OTHER LANGUAGES"),
       {{WizardProjectType::Rust,
         tr("Rust Application"),
         tr("Debug-ready Rust application supporting Cargo, Bazel, or Generic Script."),
         QStringLiteral("rust cargo rs")},
        {WizardProjectType::Odin,
         tr("Odin Application"),
         tr("Debug-ready Odin application with ols.json language server configuration."),
         QStringLiteral("odin ols")},
        {WizardProjectType::Zig,
         tr("Zig Application"),
         tr("Zig application with build.zig, build.zig.zon, and unit test step."),
         QStringLiteral("zig zon")}}},
      {tr("IMPORT & EXISTING"),
       {{WizardProjectType::ImportExisting,
         tr("Import Existing Source Tree"),
         tr("Initializes .gridlock/ workspace configuration in an existing repository."),
         QStringLiteral("import existing folder repository")},
        {WizardProjectType::ExistingBinarySlurm,
         tr("Existing Binary / Slurm Target"),
         tr("Wraps a pre-compiled ELF executable with optional Slurm batch script."),
         QStringLiteral("existing binary elf slurm sbatch")}}},
  };

  int firstItemRow = -1;
  auto addHeader = [&](const QString &title) {
    auto *hdr = new QListWidgetItem(title, m_templateList);
    hdr->setFlags(Qt::NoItemFlags);
    hdr->setFont(hdrFont);
    hdr->setForeground(QColor(pal.mutedTextHex));
    hdr->setData(kRoleIsCategoryHeader, true);
    hdr->setSizeHint(QSize(0, (std::max)(22, fontMetrics().height() + 6)));
  };

  for (const auto &grp : groups) {
    addHeader(grp.title);
    for (const auto &e : grp.entries) {
      auto *item = new QListWidgetItem(iconForProjectType(static_cast<int>(e.type), pal), e.title, m_templateList);
      item->setData(kRoleProjectType, static_cast<int>(e.type));
      item->setData(kRoleIsCategoryHeader, false);
      item->setData(kRoleSearchBlob, (e.title + QLatin1Char(' ') + grp.title + QLatin1Char(' ') + e.keywords).toLower());
      item->setToolTip(e.tooltip);
      if (firstItemRow < 0) firstItemRow = m_templateList->row(item);
    }
  }

  if (!m_customTemplates.isEmpty()) {
    addHeader(tr("CUSTOM TEMPLATES"));
    for (const auto &tmpl : m_customTemplates) {
      const QString fmtLabel =
          (tmpl.format == core::CustomTemplateFormat::Lua) ? QStringLiteral("Lua") : QStringLiteral("TOML");
      const QString tip = tmpl.description.isEmpty()
                              ? tr("Custom %1 template (%2)").arg(fmtLabel, tmpl.sourceFilePath)
                              : tmpl.description;
      auto *item = new QListWidgetItem(
          iconForProjectType(static_cast<int>(WizardProjectType::Custom), pal), tmpl.name, m_templateList);
      item->setData(kRoleProjectType, static_cast<int>(WizardProjectType::Custom));
      item->setData(kRoleCustomId, tmpl.id);
      item->setData(kRoleIsCategoryHeader, false);
      item->setData(kRoleSearchBlob,
                    (tmpl.name + QLatin1Char(' ') + tmpl.category + QLatin1Char(' ') + tip).toLower());
      item->setToolTip(tip);
      if (firstItemRow < 0) firstItemRow = m_templateList->row(item);
    }
  }

  if (firstItemRow >= 0) m_templateList->setCurrentRow(firstItemRow);
}

void ProjectWizard::filterTemplateList(const QString &query) {
  if (!m_templateList) return;
  const QString needle = query.trimmed().toLower();

  QListWidgetItem *activeHeader = nullptr;
  bool headerHasVisibleChild = false;
  int firstVisibleRow = -1;

  auto finalizeHeader = [&]() {
    if (activeHeader) activeHeader->setHidden(!headerHasVisibleChild);
  };

  for (int i = 0; i < m_templateList->count(); ++i) {
    QListWidgetItem *item = m_templateList->item(i);
    if (!item) continue;
    if (isCategoryHeaderItem(item)) {
      finalizeHeader();
      activeHeader = item;
      headerHasVisibleChild = false;
      continue;
    }
    const bool matches = needle.isEmpty() || item->data(kRoleSearchBlob).toString().contains(needle);
    item->setHidden(!matches);
    if (matches) {
      headerHasVisibleChild = true;
      if (firstVisibleRow < 0) firstVisibleRow = i;
    }
  }
  finalizeHeader();

  QListWidgetItem *cur = m_templateList->currentItem();
  if ((!cur || cur->isHidden() || isCategoryHeaderItem(cur)) && firstVisibleRow >= 0) {
    m_templateList->setCurrentRow(firstVisibleRow);
  }
}

void ProjectWizard::refreshTemplateIcons() {
  if (!m_templateList) return;
  const auto pal = core::ThemeManager::activePalette();
  for (int i = 0; i < m_templateList->count(); ++i) {
    QListWidgetItem *item = m_templateList->item(i);
    if (!item) continue;
    if (isCategoryHeaderItem(item)) {
      item->setForeground(QColor(pal.mutedTextHex));
    } else {
      item->setIcon(iconForProjectType(item->data(kRoleProjectType).toInt(), pal));
    }
  }
}

void ProjectWizard::populateLanguageOptionsForType(WizardProjectType type) {
  if (!m_languageCombo) return;
  const QString prevLang = selectedLanguage();
  QSignalBlocker blocker(m_languageCombo);
  m_languageCombo->clear();

  if (m_languageRowLabel) {
    m_languageRowLabel->setText(type == WizardProjectType::Assembly ? tr("Architecture:") : tr("Language:"));
  }

  switch (type) {
    case WizardProjectType::HpcParallel:
      m_languageCombo->addItem(tr("C++"), QStringLiteral("cpp"));
      m_languageCombo->addItem(tr("C"), QStringLiteral("c"));
      m_languageCombo->addItem(tr("Fortran"), QStringLiteral("fortran"));
      break;
    case WizardProjectType::CppOrC:
      m_languageCombo->addItem(tr("C++"), QStringLiteral("cpp"));
      m_languageCombo->addItem(tr("C"), QStringLiteral("c"));
      break;
    case WizardProjectType::Fortran:
      m_languageCombo->addItem(tr("Fortran"), QStringLiteral("fortran"));
      break;
    case WizardProjectType::Assembly:
      m_languageCombo->addItem(tr("x86-64 (GAS)"), QStringLiteral("x86_64"));
      m_languageCombo->addItem(tr("ARM64 / AArch64 (GAS)"), QStringLiteral("arm64"));
      break;
    case WizardProjectType::Rust:
      m_languageCombo->addItem(tr("Rust"), QStringLiteral("rust"));
      break;
    case WizardProjectType::Odin:
      m_languageCombo->addItem(tr("Odin"), QStringLiteral("odin"));
      break;
    case WizardProjectType::Zig:
      m_languageCombo->addItem(tr("Zig"), QStringLiteral("zig"));
      break;
    case WizardProjectType::ImportExisting:
    case WizardProjectType::ExistingBinarySlurm:
    case WizardProjectType::Custom:
      break;
  }

  const int prevIdx = prevLang.isEmpty() ? -1 : m_languageCombo->findData(prevLang);
  if (prevIdx >= 0) {
    m_languageCombo->setCurrentIndex(prevIdx);
  } else if (m_languageCombo->count() > 0) {
    m_languageCombo->setCurrentIndex(0);
  }
  m_languageCombo->setEnabled(m_languageCombo->count() > 1);
}

void ProjectWizard::populateParallelModelOptionsForType(WizardProjectType type, const QString &langKey) {
  if (!m_parallelModelCombo) return;
  const QString prevModel = selectedParallelModel();
  QSignalBlocker blocker(m_parallelModelCombo);
  m_parallelModelCombo->clear();

  const bool isFortran = (langKey == QLatin1String("fortran"));
  if (type == WizardProjectType::HpcParallel) {
    m_parallelModelCombo->addItem(tr("MPI (Distributed Memory)"), QStringLiteral("mpi"));
    m_parallelModelCombo->addItem(tr("OpenMP (Shared Memory)"), QStringLiteral("openmp"));
    if (!isFortran) {
      m_parallelModelCombo->addItem(tr("POSIX Threads (Pthreads)"), QStringLiteral("pthreads"));
    }
    m_parallelModelCombo->addItem(tr("Hybrid MPI + OpenMP"), QStringLiteral("hybrid_mpi_openmp"));
  } else if (type == WizardProjectType::CppOrC) {
    m_parallelModelCombo->addItem(tr("None (Serial)"), QStringLiteral("serial"));
    m_parallelModelCombo->addItem(tr("OpenMP (Shared Memory)"), QStringLiteral("openmp"));
    m_parallelModelCombo->addItem(tr("POSIX Threads (Pthreads)"), QStringLiteral("pthreads"));
    m_parallelModelCombo->addItem(tr("MPI (Distributed Memory)"), QStringLiteral("mpi"));
    m_parallelModelCombo->addItem(tr("Hybrid MPI + OpenMP"), QStringLiteral("hybrid_mpi_openmp"));
  } else if (type == WizardProjectType::Fortran) {
    m_parallelModelCombo->addItem(tr("None (Serial)"), QStringLiteral("serial"));
    m_parallelModelCombo->addItem(tr("OpenMP (Shared Memory)"), QStringLiteral("openmp"));
    m_parallelModelCombo->addItem(tr("MPI (Distributed Memory)"), QStringLiteral("mpi"));
    m_parallelModelCombo->addItem(tr("Hybrid MPI + OpenMP"), QStringLiteral("hybrid_mpi_openmp"));
  }

  const int prevIdx = prevModel.isEmpty() ? -1 : m_parallelModelCombo->findData(prevModel);
  if (prevIdx >= 0 && type == WizardProjectType::HpcParallel) {
    m_parallelModelCombo->setCurrentIndex(prevIdx);
  } else if (m_parallelModelCombo->count() > 0) {
    m_parallelModelCombo->setCurrentIndex(0);
  }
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
    m_buildSystemCombo->addItem(core::ProjectScaffolder::buildSystemDisplayName(bs), static_cast<int>(bs));
  }
  const int defIdx = m_buildSystemCombo->findData(static_cast<int>(defKind));
  const int prevIdx = hadPrevious ? m_buildSystemCombo->findData(static_cast<int>(prevKind)) : -1;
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

void ProjectWizard::populateLanguageStandardOptions(core::ProjectTemplateId tmpl) {
  if (!m_languageStandardCombo) return;
  const QStringList standards = core::ProjectScaffolder::supportedLanguageStandardsForTemplate(tmpl);
  const QString defStd = core::ProjectScaffolder::defaultLanguageStandardForTemplate(tmpl);
  const QString prevStd = selectedLanguageStandard();

  QSignalBlocker blocker(m_languageStandardCombo);
  m_languageStandardCombo->clear();
  for (const QString &stdKey : standards) {
    m_languageStandardCombo->addItem(core::ProjectScaffolder::languageStandardDisplayName(stdKey), stdKey);
  }
  const int prevIdx = prevStd.isEmpty() ? -1 : m_languageStandardCombo->findData(prevStd);
  const int defIdx = defStd.isEmpty() ? -1 : m_languageStandardCombo->findData(defStd);
  if (prevIdx >= 0) {
    m_languageStandardCombo->setCurrentIndex(prevIdx);
  } else if (defIdx >= 0) {
    m_languageStandardCombo->setCurrentIndex(defIdx);
  } else if (m_languageStandardCombo->count() > 0) {
    m_languageStandardCombo->setCurrentIndex(0);
  }
}

void ProjectWizard::onProjectTypeSelectionChanged() {
  if (m_templateList && isCategoryHeaderItem(m_templateList->currentItem())) return;
  const auto type = selectedProjectType();
  populateLanguageOptionsForType(type);
  populateParallelModelOptionsForType(type, selectedLanguage());
  onLanguageOrParallelChanged();
  updateStepChrome();
}

void ProjectWizard::onLanguageOrParallelChanged() {
  const auto tmpl = selectedTemplate();
  populateBuildSystemOptions(tmpl);
  populateLanguageStandardOptions(tmpl);
  syncResolvedTemplateUi();
}

void ProjectWizard::syncResolvedTemplateUi() {
  const auto type = selectedProjectType();
  const auto tmpl = selectedTemplate();
  const bool creation = core::ProjectScaffolder::isCreationTemplate(tmpl);
  const bool isCustom = (tmpl == core::ProjectTemplateId::Custom);
  const bool usesMpi = core::ProjectScaffolder::templateUsesMpi(tmpl);

  // Step 1 Overview Title, Description & Highlights
  QString typeTitle;
  QString typeDesc;
  QString highlights;
  switch (type) {
    case WizardProjectType::HpcParallel:
      typeTitle = tr("HPC / Parallel Application");
      typeDesc = tr("Create a multi-rank or multi-threaded HPC starter configured with debug symbols (-g -O0).");
      highlights = tr("Languages: C++, C, Fortran\n"
                      "Parallel Models: MPI, OpenMP, POSIX Threads (Pthreads), Hybrid MPI + OpenMP\n"
                      "Build Systems: CMake, Meson, Bazel, Ninja, Xmake, Autotools, Makefile, Single-File");
      break;
    case WizardProjectType::CppOrC:
      typeTitle = tr("C / C++ Application");
      typeDesc = tr("Create a native C++ or C application with your preferred language standard and build system.");
      highlights = tr("Languages: C++, C (selectable C++11 through C++23 or C99 through C23)\n"
                      "Parallel Models: Serial (default), OpenMP, Pthreads, MPI, or Hybrid\n"
                      "Build Systems: CMake, Meson, Bazel, Ninja, Xmake, Autotools, Makefile");
      break;
    case WizardProjectType::Fortran:
      typeTitle = tr("Fortran Application");
      typeDesc = tr("Create a Fortran application with module layout, unit tests, and debug flags.");
      highlights = tr("Language Standards: Fortran 2018, 2008, 2003, 95\n"
                      "Parallel Models: Serial (default), OpenMP, MPI, or Hybrid MPI + OpenMP\n"
                      "Build Systems: FPM, CMake, Meson, Bazel, Ninja, Autotools, Makefile");
      break;
    case WizardProjectType::Assembly:
      typeTitle = tr("Assembly");
      typeDesc = tr("Create a debuggable GNU Assembly (GAS) starter exercising registers for stepi/nexti inspection.");
      highlights = tr("Architectures: x86-64 (GAS), ARM64 / AArch64 (GAS with CROSS_COMPILE)\n"
                      "Build Systems: Makefile, CMake, Meson, Ninja, Generic Script");
      break;
    case WizardProjectType::Rust:
      typeTitle = tr("Rust Application");
      typeDesc = core::ProjectScaffolder::templateDescription(core::ProjectTemplateId::RustCargo);
      highlights = tr("Build Systems: Cargo (default), Bazel, Generic Script\n"
                      "Includes debug profile configuration and an example unit test.");
      break;
    case WizardProjectType::Odin:
      typeTitle = tr("Odin Application");
      typeDesc = core::ProjectScaffolder::templateDescription(core::ProjectTemplateId::OdinApp);
      highlights = tr("Build Systems: Odin (default), Generic Script\n"
                      "Includes ols.json for Odin Language Server support.");
      break;
    case WizardProjectType::Zig:
      typeTitle = tr("Zig Application");
      typeDesc = core::ProjectScaffolder::templateDescription(core::ProjectTemplateId::ZigApp);
      highlights = tr("Build Systems: Zig (default), Generic Script\n"
                      "Includes build.zig, build.zig.zon, and a built-in test step.");
      break;
    case WizardProjectType::ImportExisting:
      typeTitle = tr("Import Existing Source Tree");
      typeDesc = core::ProjectScaffolder::templateDescription(core::ProjectTemplateId::ImportExisting);
      highlights = tr("Preserves all existing source and build files.\n"
                      "Creates only .gridlock/ workspace configuration for debugging and navigation.");
      break;
    case WizardProjectType::ExistingBinarySlurm:
      typeTitle = tr("Existing Binary / Slurm Target");
      typeDesc = core::ProjectScaffolder::templateDescription(core::ProjectTemplateId::ExistingBinarySlurm);
      highlights = tr("Targets an existing compiled ELF binary without generating source files.\n"
                      "Optionally generates a starter job.sbatch script for Slurm clusters.");
      break;
    case WizardProjectType::Custom: {
      const QString cid = selectedCustomTemplateId();
      const core::CustomProjectTemplate *found = nullptr;
      for (const auto &entry : m_customTemplates) {
        if (entry.id == cid) {
          found = &entry;
          break;
        }
      }
      typeTitle = found ? found->name : core::ProjectScaffolder::templateDisplayName(tmpl);
      typeDesc = (found && !found->description.isEmpty())
                     ? found->description
                     : core::ProjectScaffolder::templateDescription(tmpl);
      highlights = tr("User-defined template loaded from your GridLock config directory.");
      break;
    }
  }

  if (m_templateTitleLabel) m_templateTitleLabel->setText(typeTitle);
  if (m_templateDescLabel) m_templateDescLabel->setText(typeDesc);
  if (m_overviewHighlightsLabel) m_overviewHighlightsLabel->setText(highlights);
  if (m_page2TitleLabel) m_page2TitleLabel->setText(typeTitle);

  // Step 2 Form row visibility & resolved summary
  if (m_langRuntimeForm) {
    const bool hasLang = m_languageCombo && m_languageCombo->count() > 0;
    const bool hasStd = m_languageStandardCombo && m_languageStandardCombo->count() > 0;
    const bool hasParallel = m_parallelModelCombo && m_parallelModelCombo->count() > 0;
    m_langRuntimeForm->setRowVisible(m_languageCombo, hasLang);
    m_langRuntimeForm->setRowVisible(m_languageStandardCombo, creation && !isCustom && hasStd);
    m_langRuntimeForm->setRowVisible(m_parallelModelCombo, hasParallel);
    m_langRuntimeForm->setRowVisible(m_buildSystemCombo, creation && !isCustom);
  }
  if (m_buildSystemCombo) m_buildSystemCombo->setEnabled(creation && !isCustom);

  QStringList summaryBits;
  summaryBits << (isCustom ? typeTitle : core::ProjectScaffolder::templateDisplayName(tmpl));
  if (m_languageStandardCombo && m_languageStandardCombo->count() > 0) {
    summaryBits << m_languageStandardCombo->currentText();
  }
  if (creation && !isCustom && m_buildSystemCombo && m_buildSystemCombo->count() > 0) {
    summaryBits << m_buildSystemCombo->currentText();
  }
  if (m_runEnvWidget) {
    m_runEnvWidget->syncDefaults(tmpl, projectName());
    const auto runEnv = m_runEnvWidget->runEnvironment();
    if (runEnv != core::ProjectRunEnvironment::LocalHost) {
      summaryBits << core::ProjectScaffolder::runEnvironmentDisplayName(runEnv);
    }
  }
  if (m_page2SummaryLabel) {
    m_page2SummaryLabel->setText(
        QStringLiteral("%1\n%2")
            .arg(summaryBits.join(QStringLiteral("  |  ")),
                 isCustom ? typeDesc : core::ProjectScaffolder::templateDescription(tmpl)));
  }
  if (m_page3ConfigSummaryLabel) {
    m_page3ConfigSummaryLabel->setText(summaryBits.join(QStringLiteral("  |  ")));
  }

  // Step 3 Core rows vs Advanced Options slots
  if (m_coreForm) {
    m_coreForm->setRowVisible(m_baseLocationField, creation);
    m_coreForm->setRowVisible(m_coreRanksField, usesMpi);
    if (creation) {
      if (m_advWorkspaceDirSlot && m_advWorkspaceDirSlot->layout() &&
          m_importLocationField->parentWidget() != m_advWorkspaceDirSlot) {
        m_advWorkspaceDirSlot->layout()->addWidget(m_importLocationField);
      }
      m_coreForm->setRowVisible(m_coreImportLocationSlot, false);
      if (m_advWorkspaceForm) m_advWorkspaceForm->setRowVisible(m_advWorkspaceDirSlot, true);

      if (m_advTargetExecSlot && m_advTargetExecSlot->layout() &&
          m_coreTargetExecField->parentWidget() != m_advTargetExecSlot) {
        m_advTargetExecSlot->layout()->addWidget(m_coreTargetExecField);
      }
      m_coreForm->setRowVisible(m_coreTargetExecSlot, false);
      if (m_execForm) m_execForm->setRowVisible(m_advTargetExecSlot, true);
    } else {
      if (m_coreImportLocationSlot && m_coreImportLocationSlot->layout() &&
          m_importLocationField->parentWidget() != m_coreImportLocationSlot) {
        m_coreImportLocationSlot->layout()->addWidget(m_importLocationField);
      }
      m_coreForm->setRowVisible(m_coreImportLocationSlot, true);
      if (m_advWorkspaceForm) m_advWorkspaceForm->setRowVisible(m_advWorkspaceDirSlot, false);

      if (m_coreTargetExecSlot && m_coreTargetExecSlot->layout() &&
          m_coreTargetExecField->parentWidget() != m_coreTargetExecSlot) {
        m_coreTargetExecSlot->layout()->addWidget(m_coreTargetExecField);
      }
      m_coreForm->setRowVisible(m_coreTargetExecSlot, true);
      if (m_execForm) m_execForm->setRowVisible(m_advTargetExecSlot, false);
    }
  }

  if (m_gitIgnoreCheck) m_gitIgnoreCheck->setEnabled(creation);
  if (m_slurmScriptCheck && tmpl == core::ProjectTemplateId::ExistingBinarySlurm) {
    m_slurmScriptCheck->setChecked(true);
  }
  updateToolchainPrereqPill();
  updateResolvedPathLabel();
  updateMpiPreviewAndLabels();
  updateGeneratedFilesPreview();
  updateAdvancedSummaryLabel();
  validateCurrentPage();
}

core::ProjectTemplateId ProjectWizard::selectedTemplate() const {
  const auto type = selectedProjectType();
  const QString lang = selectedLanguage();
  const QString par = selectedParallelModel();

  switch (type) {
    case WizardProjectType::HpcParallel:
    case WizardProjectType::CppOrC:
    case WizardProjectType::Fortran: {
      if (lang == QLatin1String("fortran")) {
        if (par == QLatin1String("mpi")) return core::ProjectTemplateId::MpiFortran;
        if (par == QLatin1String("hybrid_mpi_openmp")) return core::ProjectTemplateId::MpiOpenMpFortran;
        if (par == QLatin1String("openmp")) return core::ProjectTemplateId::OpenMpFortran;
        return core::ProjectTemplateId::FortranFpm;
      }
      if (lang == QLatin1String("c")) {
        if (par == QLatin1String("mpi")) return core::ProjectTemplateId::MpiC;
        if (par == QLatin1String("hybrid_mpi_openmp")) return core::ProjectTemplateId::MpiOpenMpC;
        if (par == QLatin1String("openmp")) return core::ProjectTemplateId::OpenMpC;
        if (par == QLatin1String("pthreads")) return core::ProjectTemplateId::PthreadsC;
        return core::ProjectTemplateId::CApp;
      }
      // C++
      if (par == QLatin1String("mpi") || (type == WizardProjectType::HpcParallel && par.isEmpty())) {
        return core::ProjectTemplateId::MpiCpp;
      }
      if (par == QLatin1String("hybrid_mpi_openmp")) return core::ProjectTemplateId::MpiOpenMpCpp;
      if (par == QLatin1String("openmp")) return core::ProjectTemplateId::OpenMpCpp;
      if (par == QLatin1String("pthreads")) return core::ProjectTemplateId::PthreadsCpp;
      return core::ProjectTemplateId::Cpp23;
    }
    case WizardProjectType::Assembly:
      return (lang == QLatin1String("arm64")) ? core::ProjectTemplateId::AsmArm64
                                              : core::ProjectTemplateId::AsmX86_64;
    case WizardProjectType::Rust:
      return core::ProjectTemplateId::RustCargo;
    case WizardProjectType::Odin:
      return core::ProjectTemplateId::OdinApp;
    case WizardProjectType::Zig:
      return core::ProjectTemplateId::ZigApp;
    case WizardProjectType::ImportExisting:
      return core::ProjectTemplateId::ImportExisting;
    case WizardProjectType::ExistingBinarySlurm:
      return core::ProjectTemplateId::ExistingBinarySlurm;
    case WizardProjectType::Custom:
      return core::ProjectTemplateId::Custom;
  }
  return core::ProjectTemplateId::MpiCpp;
}

void ProjectWizard::setSelectedTemplate(core::ProjectTemplateId id) {
  if (!m_templateList) return;

  WizardProjectType targetType = WizardProjectType::HpcParallel;
  QString lang;
  QString parallel;

  switch (id) {
    case core::ProjectTemplateId::MpiCpp:
      targetType = WizardProjectType::HpcParallel; lang = QStringLiteral("cpp"); parallel = QStringLiteral("mpi"); break;
    case core::ProjectTemplateId::MpiC:
      targetType = WizardProjectType::HpcParallel; lang = QStringLiteral("c"); parallel = QStringLiteral("mpi"); break;
    case core::ProjectTemplateId::MpiOpenMpCpp:
      targetType = WizardProjectType::HpcParallel; lang = QStringLiteral("cpp"); parallel = QStringLiteral("hybrid_mpi_openmp"); break;
    case core::ProjectTemplateId::MpiOpenMpC:
      targetType = WizardProjectType::HpcParallel; lang = QStringLiteral("c"); parallel = QStringLiteral("hybrid_mpi_openmp"); break;
    case core::ProjectTemplateId::MpiFortran:
      targetType = WizardProjectType::HpcParallel; lang = QStringLiteral("fortran"); parallel = QStringLiteral("mpi"); break;
    case core::ProjectTemplateId::MpiOpenMpFortran:
      targetType = WizardProjectType::HpcParallel; lang = QStringLiteral("fortran"); parallel = QStringLiteral("hybrid_mpi_openmp"); break;
    case core::ProjectTemplateId::OpenMpCpp:
      targetType = WizardProjectType::HpcParallel; lang = QStringLiteral("cpp"); parallel = QStringLiteral("openmp"); break;
    case core::ProjectTemplateId::OpenMpC:
      targetType = WizardProjectType::HpcParallel; lang = QStringLiteral("c"); parallel = QStringLiteral("openmp"); break;
    case core::ProjectTemplateId::OpenMpFortran:
      targetType = WizardProjectType::HpcParallel; lang = QStringLiteral("fortran"); parallel = QStringLiteral("openmp"); break;
    case core::ProjectTemplateId::PthreadsCpp:
      targetType = WizardProjectType::HpcParallel; lang = QStringLiteral("cpp"); parallel = QStringLiteral("pthreads"); break;
    case core::ProjectTemplateId::PthreadsC:
      targetType = WizardProjectType::HpcParallel; lang = QStringLiteral("c"); parallel = QStringLiteral("pthreads"); break;
    case core::ProjectTemplateId::Cpp23:
      targetType = WizardProjectType::CppOrC; lang = QStringLiteral("cpp"); parallel = QStringLiteral("serial"); break;
    case core::ProjectTemplateId::CApp:
      targetType = WizardProjectType::CppOrC; lang = QStringLiteral("c"); parallel = QStringLiteral("serial"); break;
    case core::ProjectTemplateId::FortranFpm:
      targetType = WizardProjectType::Fortran; lang = QStringLiteral("fortran"); parallel = QStringLiteral("serial"); break;
    case core::ProjectTemplateId::AsmX86_64:
      targetType = WizardProjectType::Assembly; lang = QStringLiteral("x86_64"); break;
    case core::ProjectTemplateId::AsmArm64:
      targetType = WizardProjectType::Assembly; lang = QStringLiteral("arm64"); break;
    case core::ProjectTemplateId::RustCargo:
      targetType = WizardProjectType::Rust; lang = QStringLiteral("rust"); break;
    case core::ProjectTemplateId::OdinApp:
      targetType = WizardProjectType::Odin; lang = QStringLiteral("odin"); break;
    case core::ProjectTemplateId::ZigApp:
      targetType = WizardProjectType::Zig; lang = QStringLiteral("zig"); break;
    case core::ProjectTemplateId::ImportExisting:
      targetType = WizardProjectType::ImportExisting; break;
    case core::ProjectTemplateId::ExistingBinarySlurm:
      targetType = WizardProjectType::ExistingBinarySlurm; break;
    case core::ProjectTemplateId::Custom:
      targetType = WizardProjectType::Custom; break;
  }

  {
    QSignalBlocker listBlocker(m_templateList);
    for (int i = 0; i < m_templateList->count(); ++i) {
      QListWidgetItem *item = m_templateList->item(i);
      if (!item || isCategoryHeaderItem(item)) continue;
      if (item->data(kRoleProjectType).toInt() == static_cast<int>(targetType)) {
        m_templateList->setCurrentRow(i);
        break;
      }
    }
  }

  populateLanguageOptionsForType(targetType);
  if (!lang.isEmpty() && m_languageCombo) {
    QSignalBlocker b(m_languageCombo);
    const int idx = m_languageCombo->findData(lang);
    if (idx >= 0) m_languageCombo->setCurrentIndex(idx);
  }
  populateParallelModelOptionsForType(targetType, selectedLanguage());
  if (!parallel.isEmpty() && m_parallelModelCombo) {
    QSignalBlocker b(m_parallelModelCombo);
    const int idx = m_parallelModelCombo->findData(parallel);
    if (idx >= 0) m_parallelModelCombo->setCurrentIndex(idx);
  }
  onLanguageOrParallelChanged();
  updateStepChrome();
}

QString ProjectWizard::selectedCustomTemplateId() const {
  if (!m_templateList || !m_templateList->currentItem() || isCategoryHeaderItem(m_templateList->currentItem())) {
    return QString();
  }
  if (selectedProjectType() != WizardProjectType::Custom) return QString();
  return m_templateList->currentItem()->data(kRoleCustomId).toString();
}

void ProjectWizard::setSelectedCustomTemplate(const QString &customId) {
  if (!m_templateList || customId.trimmed().isEmpty()) return;
  const QString target = customId.trimmed();
  for (int i = 0; i < m_templateList->count(); ++i) {
    QListWidgetItem *item = m_templateList->item(i);
    if (!item || isCategoryHeaderItem(item)) continue;
    if (item->data(kRoleProjectType).toInt() == static_cast<int>(WizardProjectType::Custom) &&
        item->data(kRoleCustomId).toString() == target) {
      m_templateList->setCurrentRow(i);
      onProjectTypeSelectionChanged();
      return;
    }
  }
}

}  // namespace gridlock::ui::dialogs
