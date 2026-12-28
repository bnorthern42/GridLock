/**
 * @file ProjectWizard.cpp
 * @brief Guided 3-step New Project wizard layout: step indicator bar, Project Type page,
 *        Language & Runtime page, Location & Create page, and sticky navigation footer.
 */

#include "ProjectWizard.hpp"
#include "ProjectWizardRunEnvWidget.hpp"

#include "../../../core/hpc/gdb/MpiLauncherCommandBuilder.hpp"
#include "../../../core/managers/ConfigManager.hpp"
#include "../../../core/managers/ThemeManager.hpp"
#include "../../../core/mpi/MpiLimits.hpp"
#include "../../utils/FileDialogHelper.hpp"

#include <algorithm>

#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QListWidgetItem>
#include <QScreen>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStyle>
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

QFrame *makeHairlineDivider(QWidget *parent) {
  auto *line = new QFrame(parent);
  line->setObjectName(QStringLiteral("wizardDividerLine"));
  line->setFrameShape(QFrame::HLine);
  line->setFrameShadow(QFrame::Plain);
  line->setFixedHeight(1);
  return line;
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

  m_stepBar = createStepHeaderBar(this);
  rootLayout->addWidget(m_stepBar, 0);

  m_stepStack = new QStackedWidget(this);
  m_stepStack->setObjectName(QStringLiteral("wizardStepStack"));
  m_pageProjectType = createProjectTypePage(m_stepStack);
  m_pageLanguageRuntime = createLanguageRuntimePage(m_stepStack);
  m_pageLocationCreate = createLocationCreatePage(m_stepStack);
  m_stepStack->addWidget(m_pageProjectType);
  m_stepStack->addWidget(m_pageLanguageRuntime);
  m_stepStack->addWidget(m_pageLocationCreate);
  rootLayout->addWidget(m_stepStack, 1);

  // Sticky footer with workspace-trust notice and Back / Next / Create Project / Cancel navigation.
  auto *footerWrap = new QWidget(this);
  footerWrap->setObjectName(QStringLiteral("wizardFooterWrap"));
  auto *footerLay = new QHBoxLayout(footerWrap);
  footerLay->setContentsMargins(20, 10, 20, 10);
  footerLay->setSpacing(10);

  m_trustHintLabel = new QLabel(
      tr("New projects open in Restricted Mode until you trust the folder."), footerWrap);
  m_trustHintLabel->setObjectName(QStringLiteral("wizardTrustHintLabel"));
  footerLay->addWidget(m_trustHintLabel, 1);

  m_backBtn = new QPushButton(tr("Back"), footerWrap);
  m_backBtn->setObjectName(QStringLiteral("wizardBackBtn"));
  m_backBtn->setAccessibleName(tr("Previous wizard step"));
  m_backBtn->setProperty("role", QStringLiteral("secondaryBtn"));
  m_backBtn->setCursor(Qt::PointingHandCursor);
  connect(m_backBtn, &QPushButton::clicked, this, &ProjectWizard::goToPreviousStep);
  footerLay->addWidget(m_backBtn, 0);

  m_nextBtn = new QPushButton(tr("Next"), footerWrap);
  m_nextBtn->setObjectName(QStringLiteral("wizardNextBtn"));
  m_nextBtn->setAccessibleName(tr("Next wizard step"));
  m_nextBtn->setProperty("role", QStringLiteral("primaryBtn"));
  m_nextBtn->setCursor(Qt::PointingHandCursor);
  connect(m_nextBtn, &QPushButton::clicked, this, &ProjectWizard::goToNextStep);
  footerLay->addWidget(m_nextBtn, 0);

  m_footerButtons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, footerWrap);
  m_footerButtons->setObjectName(QStringLiteral("wizardFooterButtons"));
  m_createBtn = m_footerButtons->button(QDialogButtonBox::Ok);
  if (m_createBtn) {
    m_createBtn->setObjectName(QStringLiteral("wizardCreateProjectBtn"));
    m_createBtn->setAccessibleName(tr("Create Project"));
    m_createBtn->setText(tr("Create Project"));
    m_createBtn->setCursor(Qt::PointingHandCursor);
  }
  if (QPushButton *cancelBtn = m_footerButtons->button(QDialogButtonBox::Cancel)) {
    cancelBtn->setObjectName(QStringLiteral("wizardCancelBtn"));
    cancelBtn->setAccessibleName(tr("Cancel"));
    cancelBtn->setProperty("role", QStringLiteral("secondaryBtn"));
    cancelBtn->setCursor(Qt::PointingHandCursor);
    cancelBtn->setText(tr("Cancel"));
  }
  connect(m_footerButtons, &QDialogButtonBox::accepted, this, [this]() {
    if (validateCurrentPage()) accept();
  });
  connect(m_footerButtons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  footerLay->addWidget(m_footerButtons, 0);
  rootLayout->addWidget(footerWrap, 0);

  reloadCustomTemplates();
  syncSynthesizedWorkspacePath();
  onProjectTypeSelectionChanged();
  setCurrentStepIndex(0);
  reloadStyle();

  const QString mpiBin = mpiExecutable();
  core::MpiLauncherCommandBuilder::warmCacheAsync(
      mpiBin, this, [this](core::MpiLauncherFamily) { updateMpiPreviewAndLabels(); });

  connect(&core::managers::ThemeManager::instance(), &core::managers::ThemeManager::themeModeChanged,
          this, [this](bool) { reloadStyle(); });
}

QWidget *ProjectWizard::createStepHeaderBar(QWidget *parent) {
  auto *bar = new QFrame(parent);
  bar->setObjectName(QStringLiteral("wizardStepBar"));
  auto *row = new QHBoxLayout(bar);
  row->setContentsMargins(20, 10, 20, 10);
  row->setSpacing(8);

  const std::array<QString, 3> labels = {
      tr("1. Project Type"),
      tr("2. Language && Runtime"),
      tr("3. Location && Create"),
  };
  for (int i = 0; i < 3; ++i) {
    if (i > 0) {
      auto *sep = new QLabel(QStringLiteral(">"), bar);
      sep->setObjectName(QStringLiteral("wizardStepChevron"));
      row->addWidget(sep, 0);
    }
    auto *btn = new QPushButton(labels[static_cast<std::size_t>(i)], bar);
    btn->setObjectName(QStringLiteral("wizardStepBtn_%1").arg(i));
    QString accLabel = labels[static_cast<std::size_t>(i)];
    accLabel.replace(QStringLiteral("&&"), QStringLiteral("&"));
    btn->setAccessibleName(tr("Wizard step %1").arg(accLabel));
    btn->setProperty("role", QStringLiteral("stepPill"));
    btn->setCursor(Qt::PointingHandCursor);
    btn->setAutoDefault(false);
    connect(btn, &QPushButton::clicked, this, [this, i]() { setCurrentStepIndex(i); });
    m_stepButtons[static_cast<std::size_t>(i)] = btn;
    row->addWidget(btn, 0);
  }
  row->addStretch(1);
  return bar;
}

QWidget *ProjectWizard::createProjectTypePage(QWidget *parent) {
  auto *page = new QWidget(parent);
  page->setObjectName(QStringLiteral("wizardPageProjectType"));
  auto *splitRow = new QHBoxLayout(page);
  splitRow->setContentsMargins(0, 0, 0, 0);
  splitRow->setSpacing(0);

  m_templateRail = createTemplateRail(page);
  splitRow->addWidget(m_templateRail, 0);

  auto *overviewPane = new QWidget(page);
  overviewPane->setObjectName(QStringLiteral("wizardTypeOverviewPane"));
  auto *ovLay = new QVBoxLayout(overviewPane);
  ovLay->setContentsMargins(28, 24, 28, 20);
  ovLay->setSpacing(12);

  m_templateTitleLabel = new QLabel(overviewPane);
  m_templateTitleLabel->setObjectName(QStringLiteral("wizardTemplateTitleLabel"));
  m_templateDescLabel = new QLabel(overviewPane);
  m_templateDescLabel->setObjectName(QStringLiteral("wizardTemplateDescLabel"));
  m_templateDescLabel->setWordWrap(true);

  auto *pillRow = new QHBoxLayout();
  pillRow->setContentsMargins(0, 2, 0, 0);
  pillRow->setSpacing(6);
  m_toolchainPrereqPill = new QLabel(overviewPane);
  m_toolchainPrereqPill->setObjectName(QStringLiteral("wizardToolchainPrereqPill"));
  m_toolchainPrereqPill->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  pillRow->addWidget(m_toolchainPrereqPill, 0);
  pillRow->addStretch(1);

  ovLay->addWidget(m_templateTitleLabel);
  ovLay->addWidget(m_templateDescLabel);
  ovLay->addLayout(pillRow);
  ovLay->addWidget(makeHairlineDivider(overviewPane));

  auto *card = new QFrame(overviewPane);
  card->setObjectName(QStringLiteral("wizardOverviewCard"));
  auto *cardLay = new QVBoxLayout(card);
  cardLay->setContentsMargins(16, 14, 16, 14);
  cardLay->setSpacing(8);

  auto *cardHdr = new QLabel(tr("What You Can Configure"), card);
  cardHdr->setObjectName(QStringLiteral("wizardSubSectionLabel"));
  cardLay->addWidget(cardHdr);

  m_overviewHighlightsLabel = new QLabel(card);
  m_overviewHighlightsLabel->setObjectName(QStringLiteral("wizardOverviewHighlightsLabel"));
  m_overviewHighlightsLabel->setWordWrap(true);
  cardLay->addWidget(m_overviewHighlightsLabel);
  ovLay->addWidget(card);

  auto *hintLbl = new QLabel(tr("Click Next or double-click a project type to continue."), overviewPane);
  hintLbl->setObjectName(QStringLiteral("wizardStepHintLabel"));
  ovLay->addWidget(hintLbl);
  ovLay->addStretch(1);

  splitRow->addWidget(overviewPane, 1);
  return page;
}

QWidget *ProjectWizard::createLanguageRuntimePage(QWidget *parent) {
  auto *page = new QWidget(parent);
  page->setObjectName(QStringLiteral("wizardPageLanguageRuntime"));
  auto *vbox = new QVBoxLayout(page);
  vbox->setContentsMargins(32, 24, 32, 20);
  vbox->setSpacing(14);

  m_page2TitleLabel = new QLabel(page);
  m_page2TitleLabel->setObjectName(QStringLiteral("wizardPage2TitleLabel"));
  m_page2SubtitleLabel = new QLabel(tr("Select the language, standard, parallel runtime, and build system."), page);
  m_page2SubtitleLabel->setObjectName(QStringLiteral("wizardTemplateDescLabel"));
  m_page2SubtitleLabel->setWordWrap(true);

  auto *pillRow = new QHBoxLayout();
  pillRow->setContentsMargins(0, 2, 0, 0);
  pillRow->setSpacing(6);
  m_page2PrereqPill = new QLabel(page);
  m_page2PrereqPill->setObjectName(QStringLiteral("wizardPage2PrereqPill"));
  m_page2PrereqPill->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  pillRow->addWidget(m_page2PrereqPill, 0);
  pillRow->addStretch(1);

  vbox->addWidget(m_page2TitleLabel);
  vbox->addWidget(m_page2SubtitleLabel);
  vbox->addLayout(pillRow);
  vbox->addWidget(makeHairlineDivider(page));

  auto *formWrap = new QWidget(page);
  formWrap->setObjectName(QStringLiteral("wizardLangRuntimeFormWrap"));
  formWrap->setMaximumWidth(680);
  m_langRuntimeForm = new QFormLayout(formWrap);
  m_langRuntimeForm->setContentsMargins(0, 6, 0, 6);
  m_langRuntimeForm->setHorizontalSpacing(16);
  m_langRuntimeForm->setVerticalSpacing(12);
  m_langRuntimeForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
  m_langRuntimeForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

  m_languageRowLabel = new QLabel(tr("Language:"), formWrap);
  m_languageCombo = new QComboBox(formWrap);
  m_languageCombo->setObjectName(QStringLiteral("wizardLanguageCombo"));
  m_languageCombo->setAccessibleName(tr("Programming Language"));
  m_languageCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_langRuntimeForm->addRow(m_languageRowLabel, m_languageCombo);

  m_languageStandardCombo = new QComboBox(formWrap);
  m_languageStandardCombo->setObjectName(QStringLiteral("wizardLanguageStandardCombo"));
  m_languageStandardCombo->setAccessibleName(tr("Language Standard"));
  m_languageStandardCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_langRuntimeForm->addRow(tr("Language Standard:"), m_languageStandardCombo);

  m_parallelModelCombo = new QComboBox(formWrap);
  m_parallelModelCombo->setObjectName(QStringLiteral("wizardParallelModelCombo"));
  m_parallelModelCombo->setAccessibleName(tr("Parallel Model"));
  m_parallelModelCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_langRuntimeForm->addRow(tr("Parallel Model:"), m_parallelModelCombo);

  m_buildSystemCombo = new QComboBox(formWrap);
  m_buildSystemCombo->setObjectName(QStringLiteral("wizardBuildSystemCombo"));
  m_buildSystemCombo->setAccessibleName(tr("Build System"));
  m_buildSystemCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_langRuntimeForm->addRow(tr("Build System:"), m_buildSystemCombo);

  vbox->addWidget(formWrap);

  auto *summaryCard = new QFrame(page);
  summaryCard->setObjectName(QStringLiteral("wizardOverviewCard"));
  summaryCard->setMaximumWidth(680);
  auto *sumLay = new QVBoxLayout(summaryCard);
  sumLay->setContentsMargins(14, 12, 14, 12);
  sumLay->setSpacing(4);
  auto *sumHdr = new QLabel(tr("Selected Configuration"), summaryCard);
  sumHdr->setObjectName(QStringLiteral("wizardSubSectionLabel"));
  sumLay->addWidget(sumHdr);
  m_page2SummaryLabel = new QLabel(summaryCard);
  m_page2SummaryLabel->setObjectName(QStringLiteral("wizardPage2SummaryLabel"));
  m_page2SummaryLabel->setWordWrap(true);
  sumLay->addWidget(m_page2SummaryLabel);
  vbox->addWidget(summaryCard);
  vbox->addStretch(1);

  connect(m_languageCombo, &QComboBox::currentIndexChanged, this, [this]() {
    populateParallelModelOptionsForType(selectedProjectType(), selectedLanguage());
    onLanguageOrParallelChanged();
  });
  connect(m_parallelModelCombo, &QComboBox::currentIndexChanged, this, [this]() {
    onLanguageOrParallelChanged();
  });
  connect(m_languageStandardCombo, &QComboBox::currentIndexChanged, this, [this]() {
    syncResolvedTemplateUi();
  });
  connect(m_buildSystemCombo, &QComboBox::currentIndexChanged, this, [this]() {
    updateToolchainPrereqPill();
    updateMpiPreviewAndLabels();
    updateGeneratedFilesPreview();
    updateAdvancedSummaryLabel();
    syncResolvedTemplateUi();
    validateCurrentPage();
  });

  return page;
}

QWidget *ProjectWizard::createLocationCreatePage(QWidget *parent) {
  auto *page = new QWidget(parent);
  page->setObjectName(QStringLiteral("wizardPageLocationCreate"));
  auto *pageLay = new QVBoxLayout(page);
  pageLay->setContentsMargins(0, 0, 0, 0);
  pageLay->setSpacing(0);

  m_rightScrollArea = new QScrollArea(page);
  m_rightScrollArea->setObjectName(QStringLiteral("wizardMpiScrollArea"));
  m_rightScrollArea->setWidgetResizable(true);
  m_rightScrollArea->setFrameShape(QFrame::NoFrame);
  m_rightScrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  m_rightScrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

  auto *rightContent = new QWidget(m_rightScrollArea);
  rightContent->setObjectName(QStringLiteral("wizardRightContent"));
  auto *rightLayout = new QVBoxLayout(rightContent);
  rightLayout->setContentsMargins(32, 22, 32, 16);
  rightLayout->setSpacing(12);

  m_page3TitleLabel = new QLabel(tr("Location & Runtime"), rightContent);
  m_page3TitleLabel->setObjectName(QStringLiteral("wizardPage3TitleLabel"));
  m_page3ConfigSummaryLabel = new QLabel(rightContent);
  m_page3ConfigSummaryLabel->setObjectName(QStringLiteral("wizardTemplateDescLabel"));
  m_page3ConfigSummaryLabel->setWordWrap(true);

  rightLayout->addWidget(m_page3TitleLabel);
  rightLayout->addWidget(m_page3ConfigSummaryLabel);
  rightLayout->addWidget(makeHairlineDivider(rightContent));

  rightLayout->addWidget(createCoreFormSection(rightContent));

  m_workspaceValidationLabel = new QLabel(rightContent);
  m_workspaceValidationLabel->setObjectName(QStringLiteral("wizardWorkspaceValidationLabel"));
  m_workspaceValidationLabel->setWordWrap(true);
  m_workspaceValidationLabel->setVisible(false);
  rightLayout->addWidget(m_workspaceValidationLabel);

  m_allowNonEmptyCheck = new QCheckBox(tr("Allow non-empty target directory (preserve existing files)"), rightContent);
  m_allowNonEmptyCheck->setObjectName(QStringLiteral("wizardAllowNonEmptyCheck"));
  m_allowNonEmptyCheck->setAccessibleName(tr("Allow non-empty target directory"));
  m_allowNonEmptyCheck->setVisible(false);
  connect(m_allowNonEmptyCheck, &QCheckBox::toggled, this, [this]() {
    updateGeneratedFilesPreview();
    validateCurrentPage();
  });
  rightLayout->addWidget(m_allowNonEmptyCheck);

  rightLayout->addWidget(createAdvancedOptionsSection(rightContent));
  rightLayout->addStretch(1);

  m_rightScrollArea->setWidget(rightContent);
  pageLay->addWidget(m_rightScrollArea, 1);
  return page;
}

void ProjectWizard::showEvent(QShowEvent *event) {
  QDialog::showEvent(event);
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
    if (m_stepStack && m_pageLocationCreate && m_rightScrollArea) {
      const QSize stackSz = m_stepStack->size().isValid() ? m_stepStack->size() : QSize(width(), height() - 96);
      m_pageLocationCreate->resize(stackSz);
      m_rightScrollArea->resize(stackSz);
    }
    if (m_templateSearchEdit) {
      m_templateSearchEdit->setFocus(Qt::OtherFocusReason);
    }
  }
}

bool ProjectWizard::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_templateSearchEdit && event && event->type() == QEvent::KeyPress) {
    auto *ke = static_cast<QKeyEvent *>(event);
    if (ke->key() == Qt::Key_Down && m_templateList) {
      for (int i = 0; i < m_templateList->count(); ++i) {
        QListWidgetItem *it = m_templateList->item(i);
        if (it && !it->isHidden() && !isCategoryHeaderItem(it)) {
          m_templateList->setCurrentRow(i);
          m_templateList->setFocus(Qt::TabFocusReason);
          return true;
        }
      }
    } else if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) && m_templateList) {
      QListWidgetItem *cur = m_templateList->currentItem();
      if (!cur || cur->isHidden() || isCategoryHeaderItem(cur)) {
        for (int i = 0; i < m_templateList->count(); ++i) {
          QListWidgetItem *it = m_templateList->item(i);
          if (it && !it->isHidden() && !isCategoryHeaderItem(it)) {
            m_templateList->setCurrentRow(i);
            break;
          }
        }
      }
      goToNextStep();
      return true;
    } else if (ke->key() == Qt::Key_Escape && !m_templateSearchEdit->text().isEmpty()) {
      m_templateSearchEdit->clear();
      return true;
    }
  }
  return QDialog::eventFilter(watched, event);
}

QWidget *ProjectWizard::createTemplateRail(QWidget *parent) {
  auto *rail = new QFrame(parent);
  rail->setObjectName(QStringLiteral("wizardTemplateRail"));
  auto *railLayout = new QVBoxLayout(rail);
  railLayout->setContentsMargins(12, 14, 12, 12);
  railLayout->setSpacing(8);

  auto *hdrLabel = new QLabel(tr("PROJECT TYPE"), rail);
  hdrLabel->setObjectName(QStringLiteral("wizardTemplateRailHeader"));
  railLayout->addWidget(hdrLabel);

  m_templateSearchEdit = new QLineEdit(rail);
  m_templateSearchEdit->setObjectName(QStringLiteral("wizardTemplateSearchEdit"));
  m_templateSearchEdit->setAccessibleName(tr("Filter project templates"));
  m_templateSearchEdit->setPlaceholderText(tr("Filter project types..."));
  m_templateSearchEdit->setClearButtonEnabled(true);
  for (QToolButton *clearBtn : m_templateSearchEdit->findChildren<QToolButton *>()) {
    clearBtn->setAccessibleName(tr("Clear template filter"));
  }
  m_templateSearchEdit->installEventFilter(this);
  connect(m_templateSearchEdit, &QLineEdit::textChanged, this, &ProjectWizard::filterTemplateList);
  railLayout->addWidget(m_templateSearchEdit);

  m_templateList = new QListWidget(rail);
  m_templateList->setObjectName(QStringLiteral("wizardTemplateList"));
  m_templateList->setAccessibleName(tr("Project templates list"));
  m_templateList->setSelectionMode(QAbstractItemView::SingleSelection);
  m_templateList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_templateList->setIconSize(QSize(18, 18));
  m_templateList->setSpacing(1);
  connect(m_templateList, &QListWidget::currentRowChanged, this, [this](int) {
    onProjectTypeSelectionChanged();
  });
  connect(m_templateList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
    if (item && !isCategoryHeaderItem(item)) goToNextStep();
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
      tr("Detected Host Toolchain\nMPI C++: %1 | Fortran: %2 | Debug: %3")
          .arg(cxxStat, fortStat, dbgStat));
  railLayout->addWidget(m_toolchainSummaryLabel);

  return rail;
}

QWidget *ProjectWizard::createCoreFormSection(QWidget *parent) {
  auto *panel = new QWidget(parent);
  panel->setObjectName(QStringLiteral("wizardCoreFormPanel"));
  m_coreForm = new QFormLayout(panel);
  m_coreForm->setContentsMargins(0, 4, 0, 4);
  m_coreForm->setHorizontalSpacing(14);
  m_coreForm->setVerticalSpacing(10);
  m_coreForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
  m_coreForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

  // 1. Project Name
  m_projectNameEdit = new QLineEdit(QStringLiteral("mpi_app"), panel);
  m_projectNameEdit->setObjectName(QStringLiteral("wizardProjectNameEdit"));
  m_projectNameEdit->setAccessibleName(tr("Project Name"));
  m_projectNameEdit->setPlaceholderText(tr("e.g., heat_solver_2d"));
  m_coreForm->addRow(tr("Project Name:"), m_projectNameEdit);

  // 2a. Base Location + live resolved path preview (creation templates)
  m_baseLocationField = new QWidget(panel);
  auto *baseCol = new QVBoxLayout(m_baseLocationField);
  baseCol->setContentsMargins(0, 0, 0, 0);
  baseCol->setSpacing(4);

  auto *baseRow = new QHBoxLayout();
  baseRow->setContentsMargins(0, 0, 0, 0);
  baseRow->setSpacing(8);
  m_baseLocationEdit = new QLineEdit(resolveInitialBaseProjectsDir(), m_baseLocationField);
  m_baseLocationEdit->setObjectName(QStringLiteral("wizardBaseLocationEdit"));
  m_baseLocationEdit->setAccessibleName(tr("Project Location"));
  m_baseBrowseBtn = new QPushButton(tr("Browse..."), m_baseLocationField);
  m_baseBrowseBtn->setObjectName(QStringLiteral("wizardBaseBrowseBtn"));
  m_baseBrowseBtn->setAccessibleName(tr("Browse project location"));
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
  baseRow->addWidget(m_baseLocationEdit, 1);
  baseRow->addWidget(m_baseBrowseBtn, 0);
  baseCol->addLayout(baseRow);

  m_resolvedPathLabel = new QLabel(m_baseLocationField);
  m_resolvedPathLabel->setObjectName(QStringLiteral("wizardResolvedPathLabel"));
  m_resolvedPathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  baseCol->addWidget(m_resolvedPathLabel);
  m_coreForm->addRow(tr("Location:"), m_baseLocationField);

  // 2b. Project Directory (Core on Import/Existing, Advanced on Creation)
  m_coreImportLocationSlot = new QWidget(panel);
  auto *coreImpSlotLay = new QVBoxLayout(m_coreImportLocationSlot);
  coreImpSlotLay->setContentsMargins(0, 0, 0, 0);
  coreImpSlotLay->setSpacing(0);

  m_importLocationField = new QWidget(m_coreImportLocationSlot);
  auto *wsRow = new QHBoxLayout(m_importLocationField);
  wsRow->setContentsMargins(0, 0, 0, 0);
  wsRow->setSpacing(8);
  m_workspaceDirEdit = new QLineEdit(m_importLocationField);
  m_workspaceDirEdit->setObjectName(QStringLiteral("wizardWorkspaceDirEdit"));
  m_workspaceDirEdit->setAccessibleName(tr("Target Directory"));
  m_workspaceBrowseBtn = new QPushButton(tr("Browse..."), m_importLocationField);
  m_workspaceBrowseBtn->setObjectName(QStringLiteral("wizardWorkspaceBrowseBtn"));
  m_workspaceBrowseBtn->setAccessibleName(tr("Browse target directory"));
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
  wsRow->addWidget(m_workspaceDirEdit, 1);
  wsRow->addWidget(m_workspaceBrowseBtn, 0);
  coreImpSlotLay->addWidget(m_importLocationField);
  m_coreForm->addRow(tr("Project Directory:"), m_coreImportLocationSlot);

  // 3a. MPI Ranks (shown only when resolved template uses MPI)
  const auto dbgSettings = core::ConfigManager::instance().debuggerSettings();
  m_coreRanksField = new QWidget(panel);
  auto *ranksRow = new QHBoxLayout(m_coreRanksField);
  ranksRow->setContentsMargins(0, 0, 0, 0);
  ranksRow->setSpacing(6);

  m_ranksBox = new QSpinBox(m_coreRanksField);
  m_ranksBox->setObjectName(QStringLiteral("wizardRanksSpin"));
  m_ranksBox->setAccessibleName(tr("Number of MPI Ranks"));
  m_ranksBox->setRange(1, gridlock::core::mpi::kMaxMpiRanks);
  m_ranksBox->setMinimumWidth(96);
  m_ranksBox->setValue(std::clamp(dbgSettings.defaultRanks > 0 ? dbgSettings.defaultRanks : 4, 1, 1024));
  ranksRow->addWidget(m_ranksBox, 0);
  ranksRow->addSpacing(4);

  auto *presetHint = new QLabel(tr("Presets:"), m_coreRanksField);
  presetHint->setObjectName(QStringLiteral("wizardRankPresetHintLabel"));
  ranksRow->addWidget(presetHint, 0);

  m_rankPresetBtns.clear();
  for (const int preset : {2, 4, 8, 16, 32}) {
    auto *pill = new QPushButton(QString::number(preset), m_coreRanksField);
    pill->setObjectName(QStringLiteral("wizardRankPreset_%1").arg(preset));
    pill->setAccessibleName(tr("Set %1 MPI ranks").arg(preset));
    pill->setProperty("role", QStringLiteral("rankPreset"));
    pill->setProperty("rankValue", preset);
    pill->setCheckable(true);
    pill->setCursor(Qt::PointingHandCursor);
    pill->setToolTip(tr("Set MPI ranks to %1").arg(preset));
    connect(pill, &QPushButton::clicked, this, [this, preset]() {
      if (m_ranksBox) m_ranksBox->setValue(preset);
      syncRankPresetButtons();
    });
    m_rankPresetBtns.append(pill);
    ranksRow->addWidget(pill, 0);
  }
  ranksRow->addStretch(1);
  syncRankPresetButtons();
  m_coreForm->addRow(tr("MPI Ranks:"), m_coreRanksField);

  // 3b. Target Executable (Core on Import/Existing, Advanced on Creation)
  m_coreTargetExecSlot = new QWidget(panel);
  auto *coreExecSlotLay = new QVBoxLayout(m_coreTargetExecSlot);
  coreExecSlotLay->setContentsMargins(0, 0, 0, 0);
  coreExecSlotLay->setSpacing(0);

  m_coreTargetExecField = new QWidget(m_coreTargetExecSlot);
  auto *execRow = new QHBoxLayout(m_coreTargetExecField);
  execRow->setContentsMargins(0, 0, 0, 0);
  execRow->setSpacing(8);
  m_targetExecEdit = new QLineEdit(m_coreTargetExecField);
  m_targetExecEdit->setObjectName(QStringLiteral("wizardTargetExecEdit"));
  m_targetExecEdit->setAccessibleName(tr("Target Executable"));
  m_targetBrowseBtn = new QPushButton(tr("Browse..."), m_coreTargetExecField);
  m_targetBrowseBtn->setObjectName(QStringLiteral("wizardTargetBrowseBtn"));
  m_targetBrowseBtn->setAccessibleName(tr("Browse target executable"));
  m_targetBrowseBtn->setProperty("role", QStringLiteral("secondaryBtn"));
  m_targetBrowseBtn->setCursor(Qt::PointingHandCursor);
  connect(m_targetBrowseBtn, &QPushButton::clicked, this, [this]() {
    const QString chosen = FileDialogHelper::getOpenFileName(
        this, tr("Select Target Executable"), projectRoot());
    if (!chosen.isEmpty()) m_targetExecEdit->setText(chosen);
  });
  execRow->addWidget(m_targetExecEdit, 1);
  execRow->addWidget(m_targetBrowseBtn, 0);
  coreExecSlotLay->addWidget(m_coreTargetExecField);
  m_coreForm->addRow(tr("Target Executable:"), m_coreTargetExecSlot);

  // 4. Run Environment (Local Host, Docker, Podman, LXD/LXC, QEMU VM)
  m_runEnvWidget = new ProjectWizardRunEnvWidget(panel);
  m_coreForm->addRow(tr("Run Environment:"), m_runEnvWidget);
  connect(m_runEnvWidget, &ProjectWizardRunEnvWidget::changed, this, [this]() {
    syncResolvedTemplateUi();
  });

  connect(m_projectNameEdit, &QLineEdit::textChanged, this, [this]() {
    if (!m_manualWorkspaceOverride) syncSynthesizedWorkspacePath();
    if (m_runEnvWidget) m_runEnvWidget->syncDefaults(selectedTemplate(), projectName());
    updateResolvedPathLabel();
    updateMpiPreviewAndLabels();
    updateGeneratedFilesPreview();
    updateAdvancedSummaryLabel();
    validateCurrentPage();
  });
  connect(m_baseLocationEdit, &QLineEdit::textChanged, this, [this]() {
    m_manualWorkspaceOverride = false;
    syncSynthesizedWorkspacePath();
    updateResolvedPathLabel();
    updateGeneratedFilesPreview();
    validateCurrentPage();
  });
  connect(m_workspaceDirEdit, &QLineEdit::textChanged, this, [this]() {
    if (!m_updatingWorkspacePath) m_manualWorkspaceOverride = true;
    updateResolvedPathLabel();
    updateGeneratedFilesPreview();
    validateCurrentPage();
  });
  connect(m_ranksBox, qOverload<int>(&QSpinBox::valueChanged), this, [this](int) {
    syncRankPresetButtons();
    updateMpiPreviewAndLabels();
    updateGeneratedFilesPreview();
    updateAdvancedSummaryLabel();
    validateCurrentPage();
  });
  connect(m_targetExecEdit, &QLineEdit::textChanged, this, [this]() {
    updateMpiPreviewAndLabels();
    updateGeneratedFilesPreview();
    validateCurrentPage();
  });

  return panel;
}

QWidget *ProjectWizard::createAdvancedOptionsSection(QWidget *parent) {
  auto *wrap = new QWidget(parent);
  wrap->setObjectName(QStringLiteral("wizardAdvancedOptionsWrap"));
  auto *vbox = new QVBoxLayout(wrap);
  vbox->setContentsMargins(0, 4, 0, 0);
  vbox->setSpacing(8);

  m_advancedOptionsToggleBtn = new QPushButton(wrap);
  m_advancedOptionsToggleBtn->setObjectName(QStringLiteral("wizardAdvancedOptionsToggleBtn"));
  m_advancedOptionsToggleBtn->setAccessibleName(tr("Toggle Advanced Options"));
  m_advancedOptionsToggleBtn->setProperty("role", QStringLiteral("disclosureBtn"));
  m_advancedOptionsToggleBtn->setCheckable(true);
  m_advancedOptionsToggleBtn->setChecked(false);
  m_advancedOptionsToggleBtn->setCursor(Qt::PointingHandCursor);
  m_advancedOptionsToggleBtn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  vbox->addWidget(m_advancedOptionsToggleBtn);

  m_advancedOptionsDrawer = new QWidget(wrap);
  m_advancedOptionsDrawer->setObjectName(QStringLiteral("wizardAdvancedOptionsDrawer"));
  m_advancedOptionsDrawer->setVisible(false);
  auto *drawerLay = new QVBoxLayout(m_advancedOptionsDrawer);
  drawerLay->setContentsMargins(12, 10, 12, 10);
  drawerLay->setSpacing(12);

  m_advWorkspaceForm = new QFormLayout();
  m_advWorkspaceForm->setContentsMargins(0, 0, 0, 0);
  m_advWorkspaceForm->setHorizontalSpacing(14);
  m_advWorkspaceForm->setVerticalSpacing(8);
  m_advWorkspaceForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
  m_advWorkspaceForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

  m_advWorkspaceDirSlot = new QWidget(m_advancedOptionsDrawer);
  auto *advDirLay = new QVBoxLayout(m_advWorkspaceDirSlot);
  advDirLay->setContentsMargins(0, 0, 0, 0);
  advDirLay->setSpacing(0);
  m_advWorkspaceForm->addRow(tr("Target Directory:"), m_advWorkspaceDirSlot);

  auto *overlaysCol = new QVBoxLayout();
  overlaysCol->setContentsMargins(0, 0, 0, 0);
  overlaysCol->setSpacing(4);
  m_gitIgnoreCheck = new QCheckBox(tr("Initialize .gitignore"), m_advancedOptionsDrawer);
  m_gitIgnoreCheck->setObjectName(QStringLiteral("wizardGitIgnoreCheck"));
  m_gitIgnoreCheck->setAccessibleName(tr("Initialize .gitignore"));
  m_gitIgnoreCheck->setChecked(true);
  m_spackEnvCheck = new QCheckBox(tr("Generate starter Spack environment (spack.yaml)"), m_advancedOptionsDrawer);
  m_spackEnvCheck->setObjectName(QStringLiteral("wizardSpackEnvCheck"));
  m_spackEnvCheck->setAccessibleName(tr("Generate starter Spack environment spack.yaml"));
  m_slurmScriptCheck = new QCheckBox(tr("Generate starter Slurm batch script (job.sbatch)"), m_advancedOptionsDrawer);
  m_slurmScriptCheck->setObjectName(QStringLiteral("wizardSlurmScriptCheck"));
  m_slurmScriptCheck->setAccessibleName(tr("Generate starter Slurm batch script job.sbatch"));
  overlaysCol->addWidget(m_gitIgnoreCheck);
  overlaysCol->addWidget(m_spackEnvCheck);
  overlaysCol->addWidget(m_slurmScriptCheck);
  m_advWorkspaceForm->addRow(tr("Starter Files:"), overlaysCol);

  for (QCheckBox *chk : {m_gitIgnoreCheck, m_spackEnvCheck, m_slurmScriptCheck}) {
    connect(chk, &QCheckBox::toggled, this, [this]() {
      updateGeneratedFilesPreview();
      updateAdvancedSummaryLabel();
      validateCurrentPage();
    });
  }
  drawerLay->addLayout(m_advWorkspaceForm);
  drawerLay->addWidget(makeHairlineDivider(m_advancedOptionsDrawer));
  drawerLay->addWidget(createMpiSection(m_advancedOptionsDrawer));
  drawerLay->addWidget(makeHairlineDivider(m_advancedOptionsDrawer));
  drawerLay->addWidget(createPreviewSection(m_advancedOptionsDrawer));
  vbox->addWidget(m_advancedOptionsDrawer);

  connect(m_advancedOptionsToggleBtn, &QPushButton::toggled, this, [this](bool open) {
    if (m_advancedOptionsDrawer) m_advancedOptionsDrawer->setVisible(open);
    updateAdvancedSummaryLabel();
  });

  return wrap;
}

QWidget *ProjectWizard::createPreviewSection(QWidget *parent) {
  auto *section = new QWidget(parent);
  auto *vbox = new QVBoxLayout(section);
  vbox->setContentsMargins(0, 0, 0, 0);
  vbox->setSpacing(6);

  auto *hdr = new QLabel(tr("Generated Workspace Files"), section);
  hdr->setObjectName(QStringLiteral("wizardSubSectionLabel"));
  vbox->addWidget(hdr);

  m_filesPreviewEdit = new QPlainTextEdit(section);
  m_filesPreviewEdit->setObjectName(QStringLiteral("wizardFilesPreviewEdit"));
  m_filesPreviewEdit->setAccessibleName(tr("Generated workspace files preview"));
  m_filesPreviewEdit->setReadOnly(true);
  m_filesPreviewEdit->setMinimumHeight(88);
  m_filesPreviewEdit->setMaximumHeight(128);
  vbox->addWidget(m_filesPreviewEdit);
  return section;
}

}  // namespace gridlock::ui::dialogs
