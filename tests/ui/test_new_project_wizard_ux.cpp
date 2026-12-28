#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>

#include "ScopedEnvGuard.hpp"
#include "core/execution/ContainerExecutionTarget.hpp"
#include "core/execution/LxdLxcExecutionTarget.hpp"
#include "core/hpc/system/RemoteTargetConfig.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/project/ProjectScaffolder.hpp"
#include "ui/dialogs/project/ProjectWizard.hpp"
#include "ui/dialogs/project/ProjectWizardRunEnvWidget.hpp"

using namespace gridlock::core;
using namespace gridlock::core::managers;
using namespace gridlock::ui::dialogs;
using gridlock::ui_test::ScopedEnvGuard;

class TestNewProjectWizardUx : public QObject {
  Q_OBJECT

 private:
  QTemporaryDir m_cfgDir;
  std::unique_ptr<ScopedEnvGuard> m_cfgEnv;

 private slots:
  void initTestCase() {
    QVERIFY(m_cfgDir.isValid());
    m_cfgEnv = std::make_unique<ScopedEnvGuard>("GRIDLOCK_TEST_CONFIG_DIR", m_cfgDir.path().toUtf8());
    ConfigManager::s_configDirOverride() = m_cfgDir.path();
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
  }

  void cleanupTestCase() {
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    ConfigManager::s_configDirOverride().clear();
    m_cfgEnv.reset();
  }

  void testUnifiedProjectTypesAndLiveSearchFilter() {
    ProjectWizard wiz;
    auto* searchEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardTemplateSearchEdit"));
    auto* list = wiz.findChild<QListWidget*>(QStringLiteral("wizardTemplateList"));
    QVERIFY(searchEdit != nullptr);
    QVERIFY(list != nullptr);

    // Step 1 uses clean version-free Project Type entries (one unified HPC / Parallel entry).
    int headerCount = 0;
    int typeCount = 0;
    int hpcMatches = 0;
    for (int i = 0; i < list->count(); ++i) {
      QListWidgetItem* it = list->item(i);
      QVERIFY(it != nullptr);
      if (it->data(Qt::UserRole + 2).toBool()) {
        ++headerCount;
        QCOMPARE(it->flags(), Qt::NoItemFlags);
      } else {
        ++typeCount;
        QVERIFY(!it->icon().isNull());
        QVERIFY2(!it->text().contains(QLatin1Char('\n')),
                 "Project type rail items should be clean single-line labels");
        QVERIFY2(!it->text().contains(QStringLiteral("C++23")) &&
                     !it->text().contains(QStringLiteral("C17")) &&
                     !it->text().contains(QStringLiteral("2008")),
                 qPrintable(QStringLiteral("Language version should not appear in project type rail: ") + it->text()));
        if (it->text().contains(QStringLiteral("HPC"))) ++hpcMatches;
      }
    }
    QCOMPARE(headerCount, 4);
    QCOMPARE(typeCount, 9);
    QCOMPARE(hpcMatches, 1);

    // Filtering by "OpenMP" surfaces the unified HPC/Parallel & C/C++ types and hides empty headers.
    searchEdit->setText(QStringLiteral("OpenMP"));
    int visibleHeaders = 0;
    int visibleTypes = 0;
    for (int i = 0; i < list->count(); ++i) {
      QListWidgetItem* it = list->item(i);
      if (it->isHidden()) continue;
      if (it->data(Qt::UserRole + 2).toBool()) ++visibleHeaders;
      else ++visibleTypes;
    }
    QVERIFY(visibleHeaders >= 1);
    QVERIFY(visibleTypes >= 1);

    // Filtering by "Rust" narrows to the Rust Application entry.
    searchEdit->setText(QStringLiteral("Rust"));
    QCOMPARE(wiz.selectedTemplate(), ProjectTemplateId::RustCargo);

    // Pressing Escape clears search cleanly and restores all 9 project types.
    QKeyEvent escEvt(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(searchEdit, &escEvt);
    QVERIFY(searchEdit->text().isEmpty());
    int restoredTypes = 0;
    for (int i = 0; i < list->count(); ++i) {
      QListWidgetItem* it = list->item(i);
      if (!it->isHidden() && !it->data(Qt::UserRole + 2).toBool()) ++restoredTypes;
    }
    QCOMPARE(restoredTypes, 9);
  }

  void testThreeStepFlowAndParallelScaffolds() {
    QTemporaryDir baseDir;
    QVERIFY(baseDir.isValid());

    ProjectWizard wiz;
    auto* nextBtn = wiz.findChild<QPushButton*>(QStringLiteral("wizardNextBtn"));
    auto* backBtn = wiz.findChild<QPushButton*>(QStringLiteral("wizardBackBtn"));
    auto* createBtn = wiz.findChild<QPushButton*>(QStringLiteral("wizardCreateProjectBtn"));
    auto* step1Btn = wiz.findChild<QPushButton*>(QStringLiteral("wizardStepBtn_1"));
    auto* nameEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"));
    auto* baseEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardBaseLocationEdit"));
    QVERIFY(nextBtn && backBtn && createBtn && step1Btn && nameEdit && baseEdit);

    // Default starts on Step 0 (Project Type = HPC / Parallel Application).
    QCOMPARE(wiz.currentStepIndex(), 0);
    QVERIFY(backBtn->isHidden());
    QVERIFY(!nextBtn->isHidden());
    QVERIFY(createBtn->isHidden());

    // Step 0 -> Step 1 -> Step 2 -> Back -> Step 1.
    nextBtn->click();
    QCOMPARE(wiz.currentStepIndex(), 1);
    QVERIFY(!backBtn->isHidden());
    QVERIFY(!nextBtn->isHidden());

    // Choose C++ + C++20 + OpenMP + CMake on Step 2 and scaffold real project.
    wiz.setSelectedLanguage(QStringLiteral("cpp"));
    wiz.setSelectedParallelModel(QStringLiteral("openmp"));
    wiz.setSelectedLanguageStandard(QStringLiteral("c++20"));
    wiz.setSelectedBuildSystem(BuildSystemKind::CMake);
    QCOMPARE(wiz.selectedTemplate(), ProjectTemplateId::OpenMpCpp);

    nextBtn->click();
    QCOMPARE(wiz.currentStepIndex(), 2);
    QVERIFY(nextBtn->isHidden());
    QVERIFY(!createBtn->isHidden());

    baseEdit->setText(baseDir.path());
    nameEdit->setText(QStringLiteral("omp_wave"));
    const auto ompRes = ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec());
    QVERIFY2(ompRes.success, qPrintable(ompRes.errorMessage));
    {
      QFile cm(QDir(ompRes.resolvedProjectRoot).filePath(QStringLiteral("CMakeLists.txt")));
      QVERIFY(cm.open(QIODevice::ReadOnly | QIODevice::Text));
      const QString txt = QString::fromUtf8(cm.readAll());
      QVERIFY(txt.contains(QStringLiteral("CMAKE_CXX_STANDARD 20")));
      QVERIFY(txt.contains(QStringLiteral("OpenMP::OpenMP_CXX")));
      QFile src(QDir(ompRes.resolvedProjectRoot).filePath(QStringLiteral("src/main.cpp")));
      QVERIFY(src.open(QIODevice::ReadOnly | QIODevice::Text));
      QVERIFY(QString::fromUtf8(src.readAll()).contains(QStringLiteral("#include <omp.h>")));
    }

    // Back to Step 2, switch to Pthreads (C++) and scaffold.
    backBtn->click();
    QCOMPARE(wiz.currentStepIndex(), 1);
    wiz.setSelectedParallelModel(QStringLiteral("pthreads"));
    QCOMPARE(wiz.selectedTemplate(), ProjectTemplateId::PthreadsCpp);
    nameEdit->setText(QStringLiteral("pthreads_workers"));
    const auto ptRes = ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec());
    QVERIFY2(ptRes.success, qPrintable(ptRes.errorMessage));
    {
      QFile cm(QDir(ptRes.resolvedProjectRoot).filePath(QStringLiteral("CMakeLists.txt")));
      QVERIFY(cm.open(QIODevice::ReadOnly | QIODevice::Text));
      QVERIFY(QString::fromUtf8(cm.readAll()).contains(QStringLiteral("Threads::Threads")));
      QFile src(QDir(ptRes.resolvedProjectRoot).filePath(QStringLiteral("src/main.cpp")));
      QVERIFY(src.open(QIODevice::ReadOnly | QIODevice::Text));
      QVERIFY(QString::fromUtf8(src.readAll()).contains(QStringLiteral("#include <pthread.h>")));
    }

    // Switch to Fortran + OpenMP and verify Fortran OpenMP scaffold.
    wiz.setSelectedLanguage(QStringLiteral("fortran"));
    wiz.setSelectedParallelModel(QStringLiteral("openmp"));
    QCOMPARE(wiz.selectedTemplate(), ProjectTemplateId::OpenMpFortran);
    nameEdit->setText(QStringLiteral("omp_fortran"));
    const auto fRes = ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec());
    QVERIFY2(fRes.success, qPrintable(fRes.errorMessage));
    {
      QFile cm(QDir(fRes.resolvedProjectRoot).filePath(QStringLiteral("CMakeLists.txt")));
      QVERIFY(cm.open(QIODevice::ReadOnly | QIODevice::Text));
      QVERIFY(QString::fromUtf8(cm.readAll()).contains(QStringLiteral("OpenMP::OpenMP_Fortran")));
    }

    // Import Existing skips Step 2 automatically (Step 0 -> Step 2 -> Back -> Step 0).
    wiz.setCurrentStepIndex(0);
    wiz.setSelectedTemplate(ProjectTemplateId::ImportExisting);
    QVERIFY(!step1Btn->isEnabled());
    nextBtn->click();
    QCOMPARE(wiz.currentStepIndex(), 2);
    backBtn->click();
    QCOMPARE(wiz.currentStepIndex(), 0);
  }

  void testProgressiveDisclosureAndResponsiveLayout() {
    ProjectWizard wiz;
    auto* advToggle = wiz.findChild<QPushButton*>(QStringLiteral("wizardAdvancedOptionsToggleBtn"));
    auto* advDrawer = wiz.findChild<QWidget*>(QStringLiteral("wizardAdvancedOptionsDrawer"));
    auto* scroll = wiz.findChild<QScrollArea*>(QStringLiteral("wizardMpiScrollArea"));
    auto* footer = wiz.findChild<QWidget*>(QStringLiteral("wizardFooterWrap"));
    QVERIFY(advToggle && advDrawer && scroll && footer);

    QVERIFY(!advToggle->isChecked());
    QVERIFY(advDrawer->isHidden());
    QVERIFY(advToggle->text().contains(QStringLiteral("Advanced Options")));
    QVERIFY(advToggle->text().contains(QStringLiteral(".gitignore")));

    // Check all 3 steps at 860x560 and 1280x720 with zero vertical overflow on Step 3 collapsed.
    for (const QSize sz : {QSize(860, 560), QSize(1280, 720)}) {
      wiz.resize(sz);
      wiz.show();
      for (int step = 0; step < 3; ++step) {
        wiz.setCurrentStepIndex(step);
        QApplication::processEvents();
        QVERIFY(wiz.rect().contains(footer->geometry()));
      }
      QCOMPARE(scroll->verticalScrollBar()->maximum(), 0);
    }

    advToggle->click();
    QApplication::processEvents();
    QVERIFY(advToggle->isChecked());
    QVERIFY(!advDrawer->isHidden());
    QVERIFY(wiz.rect().contains(footer->geometry()));

    advToggle->click();
    QApplication::processEvents();
    QVERIFY(advDrawer->isHidden());
    wiz.close();
  }

  void testInlineValidationAndStandaloneCScaffold() {
    QTemporaryDir baseDir;
    QVERIFY(baseDir.isValid());

    ProjectWizard wiz;
    auto* nameEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"));
    auto* baseEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardBaseLocationEdit"));
    auto* resolvedLbl = wiz.findChild<QLabel*>(QStringLiteral("wizardResolvedPathLabel"));
    auto* valLbl = wiz.findChild<QLabel*>(QStringLiteral("wizardWorkspaceValidationLabel"));
    auto* createBtn = wiz.findChild<QPushButton*>(QStringLiteral("wizardCreateProjectBtn"));
    auto* allowNonEmpty = wiz.findChild<QCheckBox*>(QStringLiteral("wizardAllowNonEmptyCheck"));
    QVERIFY(nameEdit && baseEdit && resolvedLbl && valLbl && createBtn && allowNonEmpty);

    wiz.setSelectedTemplate(ProjectTemplateId::CApp);
    wiz.setSelectedLanguageStandard(QStringLiteral("c23"));
    baseEdit->setText(baseDir.path());
    nameEdit->setText(QStringLiteral("calm_c_demo"));
    QVERIFY(resolvedLbl->text().contains(QDir(baseDir.path()).filePath(QStringLiteral("calm_c_demo"))));
    QVERIFY(createBtn->isEnabled());

    // Empty name triggers explicit "Error:" prefix and disables Create Project.
    nameEdit->setText(QStringLiteral("   "));
    QVERIFY(!createBtn->isEnabled());
    QVERIFY(!valLbl->isHidden());
    QVERIFY(valLbl->text().startsWith(QStringLiteral("Error:")));

    // Colliding manifest triggers error + reveals Allow Non-Empty checkbox.
    const QString occupiedDir = QDir(baseDir.path()).filePath(QStringLiteral("existing_app"));
    QVERIFY(QDir().mkpath(occupiedDir));
    {
      QFile f(QDir(occupiedDir).filePath(QStringLiteral("CMakeLists.txt")));
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("# existing project\n");
    }
    nameEdit->setText(QStringLiteral("existing_app"));
    QVERIFY(!createBtn->isEnabled());
    QVERIFY(!valLbl->isHidden());
    QVERIFY(valLbl->text().startsWith(QStringLiteral("Error:")));
    QVERIFY(!allowNonEmpty->isHidden());
    allowNonEmpty->setChecked(true);
    QVERIFY(createBtn->isEnabled());

    // Scaffold standalone C23 project on disk.
    nameEdit->setText(QStringLiteral("fresh_c23"));
    allowNonEmpty->setChecked(false);
    const auto res = ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec());
    QVERIFY2(res.success, qPrintable(res.errorMessage));
    QFile cmakeFile(QDir(res.resolvedProjectRoot).filePath(QStringLiteral("CMakeLists.txt")));
    QVERIFY(cmakeFile.open(QIODevice::ReadOnly | QIODevice::Text));
    QVERIFY(QString::fromUtf8(cmakeFile.readAll()).contains(QStringLiteral("CMAKE_C_STANDARD 23")));
    QVERIFY(QFileInfo::exists(QDir(res.resolvedProjectRoot).filePath(QStringLiteral("src/main.c"))));
  }

  void testTemplateSwitchingAdaptsFieldsAndThemeAccessibility() {
    ProjectWizard wiz;
    auto* titleLbl = wiz.findChild<QLabel*>(QStringLiteral("wizardTemplateTitleLabel"));
    auto* descLbl = wiz.findChild<QLabel*>(QStringLiteral("wizardTemplateDescLabel"));
    auto* prereqPill = wiz.findChild<QLabel*>(QStringLiteral("wizardToolchainPrereqPill"));
    auto* buildCombo = wiz.findChild<QComboBox*>(QStringLiteral("wizardBuildSystemCombo"));
    QVERIFY(titleLbl && descLbl && prereqPill && buildCombo);

    wiz.setSelectedTemplate(ProjectTemplateId::MpiCpp);
    QVERIFY(titleLbl->text().contains(QStringLiteral("HPC")));
    QVERIFY(!descLbl->text().isEmpty());
    QVERIFY(!prereqPill->text().isEmpty());

    wiz.setSelectedTemplate(ProjectTemplateId::ZigApp);
    QVERIFY(titleLbl->text().contains(QStringLiteral("Zig")));
    QCOMPARE(wiz.selectedBuildSystem(), BuildSystemKind::Zig);
    QCOMPARE(buildCombo->count(), ProjectScaffolder::supportedBuildSystemsForTemplate(ProjectTemplateId::ZigApp).size());
    if (auto* stdCombo = wiz.findChild<QComboBox*>(QStringLiteral("wizardLanguageStandardCombo"))) {
      QVERIFY(stdCombo->isHidden());
    }

    for (const QString& themeId : {QStringLiteral("gridlock_slate"), QStringLiteral("daylight_light")}) {
      ThemeManager::instance().applyTheme(themeId, false);
      wiz.reloadStyle();
      const QString qss = wiz.styleSheet();
      QVERIFY(qss.contains(QStringLiteral(":focus")));
      QVERIFY(qss.contains(ThemeManager::activePalette().accentHex));

      for (QLineEdit* e : wiz.findChildren<QLineEdit*>()) {
        if (qobject_cast<QComboBox*>(e->parentWidget()) || qobject_cast<QAbstractSpinBox*>(e->parentWidget())) {
          continue;
        }
        QVERIFY2(!e->accessibleName().isEmpty(), qPrintable(QStringLiteral("Missing accessibleName on ") + e->objectName()));
      }
      for (QComboBox* c : wiz.findChildren<QComboBox*>()) {
        QVERIFY2(!c->accessibleName().isEmpty(), qPrintable(QStringLiteral("Missing accessibleName on ") + c->objectName()));
      }
      for (QPushButton* b : wiz.findChildren<QPushButton*>()) {
        QVERIFY2(!b->accessibleName().isEmpty(), qPrintable(QStringLiteral("Missing accessibleName on ") + b->objectName()));
      }
      for (QToolButton* tb : wiz.findChildren<QToolButton*>()) {
        QVERIFY2(!tb->accessibleName().isEmpty(), qPrintable(QStringLiteral("Missing accessibleName on ") + tb->objectName()));
      }
      for (QCheckBox* chk : wiz.findChildren<QCheckBox*>()) {
        QVERIFY2(!chk->accessibleName().isEmpty(), qPrintable(QStringLiteral("Missing accessibleName on ") + chk->objectName()));
      }
    }
  }

  void testCaptureProjectWizardDocPreviews() {
    QTemporaryDir fallbackDir;
    QVERIFY(fallbackDir.isValid());
    const QString envOut = qEnvironmentVariable("GRIDLOCK_CAPTURE_WIZARD_DIR").trimmed();
    const QString outDir = envOut.isEmpty() ? fallbackDir.path() : envOut;

    const QString origTheme = ThemeManager::instance().activeThemeId();
    for (const auto& pair : QList<QPair<QString, QString>>{
             {QStringLiteral("gridlock_slate"), QStringLiteral("-dark")},
             {QStringLiteral("one_light"), QStringLiteral("-light")}}) {
      ThemeManager::instance().applyTheme(pair.first, false);
      QVERIFY(ProjectWizard::captureDocumentationPreviews(outDir, pair.second));
      for (const QString& base : {QStringLiteral("new_project_dialog"),
                                  QStringLiteral("new_project_wizard_step2"),
                                  QStringLiteral("new_project_wizard_step3"),
                                  QStringLiteral("new_project_wizard_step3_advanced")}) {
        const QFileInfo fi(QDir(outDir).filePath(base + pair.second + QStringLiteral(".png")));
        QVERIFY2(fi.exists() && fi.size() > 8000, qPrintable(fi.absoluteFilePath()));
      }
    }
    ThemeManager::instance().applyTheme(origTheme, false);
  }

  void testRunEnvironmentDockerAndPodmanScaffolds() {
    QTemporaryDir baseDir;
    QVERIFY(baseDir.isValid());

    ProjectWizard wiz;
    auto* nameEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"));
    auto* baseEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardBaseLocationEdit"));
    auto* createBtn = wiz.findChild<QPushButton*>(QStringLiteral("wizardCreateProjectBtn"));
    auto* valLbl = wiz.findChild<QLabel*>(QStringLiteral("wizardWorkspaceValidationLabel"));
    auto* runEnv = wiz.runEnvironmentWidget();
    QVERIFY(nameEdit && baseEdit && createBtn && valLbl && runEnv);

    wiz.setSelectedTemplate(ProjectTemplateId::Cpp23);
    wiz.setSelectedBuildSystem(BuildSystemKind::CMake);
    wiz.setCurrentStepIndex(2);
    baseEdit->setText(baseDir.path());

    // 1. Docker + Dockerfile + pasted custom image
    const QString customImg = QStringLiteral("ghcr.io/hpc-team/custom-solver:v2");
    wiz.setSelectedRunEnvironment(ProjectRunEnvironment::Docker);
    runEnv->setContainerInitMode(ContainerInitMode::Dockerfile);
    runEnv->setContainerImage(customImg);
    nameEdit->setText(QStringLiteral("docker_df_app"));
    QVERIFY(createBtn->isEnabled());

    const auto dfRes = ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec());
    QVERIFY2(dfRes.success, qPrintable(dfRes.errorMessage));
    {
      const QString dfPath = QDir(dfRes.resolvedProjectRoot).filePath(QStringLiteral("Dockerfile"));
      QVERIFY(QFileInfo::exists(dfPath));
      QVERIFY(!QFileInfo::exists(QDir(dfRes.resolvedProjectRoot).filePath(QStringLiteral("docker-compose.yml"))));
      QFile f(dfPath);
      QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
      const QString txt = QString::fromUtf8(f.readAll());
      QVERIFY(txt.contains(QStringLiteral("FROM ") + customImg));
      QVERIFY(txt.contains(QStringLiteral("WORKDIR /workspace")));

      const auto cfgs = LaunchConfigManager::instance().loadForWorkspace(dfRes.resolvedProjectRoot);
      QCOMPARE(cfgs.size(), 1);
      QCOMPARE(cfgs.first().executionTarget.targetId, QStringLiteral("container"));
      QCOMPARE(cfgs.first().executionTarget.container.runtime, QStringLiteral("docker"));
      QCOMPARE(cfgs.first().executionTarget.container.sourceMode, QStringLiteral("dockerfile"));
      QCOMPARE(cfgs.first().executionTarget.container.dockerfilePath, QStringLiteral("Dockerfile"));
      QCOMPARE(cfgs.first().executionTarget.container.image, QStringLiteral("docker_df_app:dev"));
      execution::ContainerExecutionTarget ct;
      const auto buildCmd = ct.beforeLaunchCommand(cfgs.first(), dfRes.resolvedProjectRoot);
      QVERIFY2(buildCmd.valid, qPrintable(buildCmd.errorMessage));
      QCOMPARE(buildCmd.program, QStringLiteral("docker"));
      const auto runCmd = ct.buildCommand(cfgs.first(), dfRes.resolvedProjectRoot);
      QVERIFY2(runCmd.valid, qPrintable(runCmd.errorMessage));
    }

    // 2. Docker + Compose only (uses pasted image directly)
    runEnv->setContainerInitMode(ContainerInitMode::Compose);
    nameEdit->setText(QStringLiteral("docker_compose_app"));
    const auto compRes = ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec());
    QVERIFY2(compRes.success, qPrintable(compRes.errorMessage));
    {
      const QString cfPath = QDir(compRes.resolvedProjectRoot).filePath(QStringLiteral("docker-compose.yml"));
      QVERIFY(QFileInfo::exists(cfPath));
      QVERIFY(!QFileInfo::exists(QDir(compRes.resolvedProjectRoot).filePath(QStringLiteral("Dockerfile"))));
      QFile f(cfPath);
      QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
      const QString txt = QString::fromUtf8(f.readAll());
      QVERIFY(txt.contains(QStringLiteral("image: ") + customImg));
      QVERIFY(txt.contains(QStringLiteral("SYS_PTRACE")));

      const auto cfgs = LaunchConfigManager::instance().loadForWorkspace(compRes.resolvedProjectRoot);
      QCOMPARE(cfgs.size(), 1);
      QCOMPARE(cfgs.first().executionTarget.container.sourceMode, QStringLiteral("image"));
      QCOMPARE(cfgs.first().executionTarget.container.image, customImg);
    }

    // 3. Docker + Existing Image Only (no Dockerfile or docker-compose.yml)
    runEnv->setContainerInitMode(ContainerInitMode::ExistingImageOnly);
    nameEdit->setText(QStringLiteral("docker_img_only"));
    const auto imgRes = ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec());
    QVERIFY2(imgRes.success, qPrintable(imgRes.errorMessage));
    QVERIFY(!QFileInfo::exists(QDir(imgRes.resolvedProjectRoot).filePath(QStringLiteral("Dockerfile"))));
    QVERIFY(!QFileInfo::exists(QDir(imgRes.resolvedProjectRoot).filePath(QStringLiteral("docker-compose.yml"))));

    // 4. Podman + Containerfile & compose.yaml
    wiz.setSelectedRunEnvironment(ProjectRunEnvironment::Podman);
    runEnv->setContainerInitMode(ContainerInitMode::DockerfileAndCompose);
    runEnv->setContainerImage(QStringLiteral("quay.io/fedora/fedora:41"));
    nameEdit->setText(QStringLiteral("podman_both_app"));
    const auto podRes = ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec());
    QVERIFY2(podRes.success, qPrintable(podRes.errorMessage));
    {
      const QString cf = QDir(podRes.resolvedProjectRoot).filePath(QStringLiteral("Containerfile"));
      const QString cy = QDir(podRes.resolvedProjectRoot).filePath(QStringLiteral("compose.yaml"));
      QVERIFY(QFileInfo::exists(cf));
      QVERIFY(QFileInfo::exists(cy));
      QFile f1(cf);
      QVERIFY(f1.open(QIODevice::ReadOnly | QIODevice::Text));
      QVERIFY(QString::fromUtf8(f1.readAll()).contains(QStringLiteral("FROM quay.io/fedora/fedora:41")));
      QFile f2(cy);
      QVERIFY(f2.open(QIODevice::ReadOnly | QIODevice::Text));
      QVERIFY(QString::fromUtf8(f2.readAll()).contains(QStringLiteral("dockerfile: Containerfile")));

      const auto cfgs = LaunchConfigManager::instance().loadForWorkspace(podRes.resolvedProjectRoot);
      QCOMPARE(cfgs.size(), 1);
      QCOMPARE(cfgs.first().executionTarget.container.runtime, QStringLiteral("podman"));
      QCOMPARE(cfgs.first().executionTarget.container.dockerfilePath, QStringLiteral("Containerfile"));
    }

    // 5. Security validation: shell injection or empty container image rejected
    runEnv->setContainerImage(QStringLiteral("ubuntu:24.04; id"));
    QVERIFY(!createBtn->isEnabled());
    QVERIFY(!valLbl->isHidden());
    QVERIFY(valLbl->text().startsWith(QStringLiteral("Error:")));
    const auto badRes = ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec());
    QVERIFY(!badRes.success);
  }

  void testRunEnvironmentLxdLxcAndQemuVmScaffolds() {
    QTemporaryDir baseDir;
    QVERIFY(baseDir.isValid());

    ProjectWizard wiz;
    auto* nameEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"));
    auto* baseEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardBaseLocationEdit"));
    auto* createBtn = wiz.findChild<QPushButton*>(QStringLiteral("wizardCreateProjectBtn"));
    auto* runEnv = wiz.runEnvironmentWidget();
    QVERIFY(nameEdit && baseEdit && createBtn && runEnv);

    wiz.setSelectedTemplate(ProjectTemplateId::AsmArm64);
    wiz.setCurrentStepIndex(2);
    baseEdit->setText(baseDir.path());

    // 1. LXD container target
    wiz.setSelectedRunEnvironment(ProjectRunEnvironment::LxdLxc);
    runEnv->setLxdBackendMode(QStringLiteral("lxd"));
    runEnv->setLxdInstanceName(QStringLiteral("arm64-dev"));
    nameEdit->setText(QStringLiteral("lxd_arm_app"));
    QVERIFY(createBtn->isEnabled());
    const auto lxdRes = ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec());
    QVERIFY2(lxdRes.success, qPrintable(lxdRes.errorMessage));
    {
      const QFileInfo scriptFi(QDir(lxdRes.resolvedProjectRoot).filePath(QStringLiteral("scripts/lxd-setup.sh")));
      QVERIFY(scriptFi.exists() && scriptFi.isExecutable());
      const auto cfgs = LaunchConfigManager::instance().loadForWorkspace(lxdRes.resolvedProjectRoot);
      QCOMPARE(cfgs.size(), 1);
      QCOMPARE(cfgs.first().executionTarget.targetId, QStringLiteral("lxd_lxc"));
      QCOMPARE(cfgs.first().executionTarget.lxdLxc.mode, QStringLiteral("lxd"));
      QCOMPARE(cfgs.first().executionTarget.lxdLxc.instanceName, QStringLiteral("arm64-dev"));
      QVERIFY(cfgs.first().executionTarget.lxdLxc.pushBinaryBeforeLaunch);
      execution::LxdLxcExecutionTarget lt;
      const auto cmd = lt.buildCommand(cfgs.first(), lxdRes.resolvedProjectRoot);
      QVERIFY2(cmd.valid, qPrintable(cmd.errorMessage));
      QCOMPARE(cmd.program, QStringLiteral("lxc"));
    }

    // Reject option injection in LXD instance name
    runEnv->setLxdInstanceName(QStringLiteral("--evil"));
    QVERIFY(!createBtn->isEnabled());
    QVERIFY(!ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec()).success);
    runEnv->setLxdInstanceName(QStringLiteral("arm64-dev"));

    // 2. QEMU VM target (auto-seeded to aarch64 for AsmArm64)
    wiz.setSelectedRunEnvironment(ProjectRunEnvironment::QemuVm);
    QCOMPARE(runEnv->qemuArch(), QStringLiteral("aarch64"));
    runEnv->setQemuGdbPort(3333);
    runEnv->setQemuSshPort(2224);
    runEnv->setQemuVmImagePath(QStringLiteral("/var/lib/vms/arm64-dev.qcow2"));
    nameEdit->setText(QStringLiteral("qemu_arm_vm"));
    QVERIFY(createBtn->isEnabled());
    const auto qemuRes = ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec());
    QVERIFY2(qemuRes.success, qPrintable(qemuRes.errorMessage));
    {
      const QString remoteToml = QDir(qemuRes.resolvedProjectRoot).filePath(QStringLiteral("remote.toml"));
      QVERIFY(QFileInfo::exists(remoteToml));
      gridlock::RemoteTargetDialogState rstate;
      QString rerr;
      QVERIFY2(gridlock::RemoteTargetConfig::loadRemoteTomlPreset(remoteToml, &rstate, &rerr), qPrintable(rerr));
      QCOMPARE(rstate.endpoints, QStringLiteral("localhost:3333"));
      QCOMPARE(rstate.gdbBinary, QStringLiteral("gdb-multiarch"));

      const QFileInfo shFi(QDir(qemuRes.resolvedProjectRoot).filePath(QStringLiteral("scripts/run-qemu.sh")));
      QVERIFY(shFi.exists() && shFi.isExecutable());
      QFile shF(shFi.absoluteFilePath());
      QVERIFY(shF.open(QIODevice::ReadOnly | QIODevice::Text));
      const QString shTxt = QString::fromUtf8(shF.readAll());
      QVERIFY(shTxt.contains(QStringLiteral("qemu-system-aarch64")));
      QVERIFY(shTxt.contains(QStringLiteral("/var/lib/vms/arm64-dev.qcow2")));

      const auto cfgs = LaunchConfigManager::instance().loadForWorkspace(qemuRes.resolvedProjectRoot);
      QCOMPARE(cfgs.size(), 1);
      QCOMPARE(cfgs.first().executionTarget.targetId, QStringLiteral("remote"));
      QCOMPARE(cfgs.first().executionTarget.remote.host, QStringLiteral("127.0.0.1"));
      QCOMPARE(cfgs.first().executionTarget.remote.sshPort, 2224);
      QCOMPARE(cfgs.first().executionTarget.remote.debugPort, 3333);
      QCOMPARE(cfgs.first().executionTarget.remote.debugMode, QStringLiteral("connect_gdbserver"));
      QCOMPARE(cfgs.first().providerOptions.value(QStringLiteral("qemu_arch")), QStringLiteral("aarch64"));
    }

    // Reject shell metacharacters in QEMU VM disk path
    runEnv->setQemuVmImagePath(QStringLiteral("/tmp/vm;id.qcow2"));
    QVERIFY(!createBtn->isEnabled());
    QVERIFY(!ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec()).success);
    runEnv->setQemuVmImagePath(QString());

    // Optional visual verification capture when GRIDLOCK_CAPTURE_RUNENV_DIR is set
    const QString capDir = qEnvironmentVariable("GRIDLOCK_CAPTURE_RUNENV_DIR").trimmed();
    if (!capDir.isEmpty()) {
      QDir().mkpath(capDir);
      const QString origTheme = ThemeManager::instance().activeThemeId();
      wiz.resize(1040, 760);
      wiz.setSelectedTemplate(ProjectTemplateId::MpiOpenMpCpp);
      nameEdit->setText(QStringLiteral("heat_solver_2d"));
      wiz.show();
      for (const auto& pair : QList<QPair<QString, QString>>{
               {QStringLiteral("gridlock_slate"), QStringLiteral("dark")},
               {QStringLiteral("one_light"), QStringLiteral("light")}}) {
        ThemeManager::instance().applyTheme(pair.first, false);
        wiz.reloadStyle();
        wiz.setCurrentStepIndex(2);

        wiz.setSelectedRunEnvironment(ProjectRunEnvironment::Docker);
        runEnv->setContainerInitMode(ContainerInitMode::DockerfileAndCompose);
        runEnv->setContainerImage(QStringLiteral("ghcr.io/hpc-team/openmpi:24.04"));
        QApplication::processEvents();
        QVERIFY(wiz.grab().save(QDir(capDir).filePath(QStringLiteral("runenv_docker_%1.png").arg(pair.second))));

        wiz.setSelectedRunEnvironment(ProjectRunEnvironment::LxdLxc);
        QApplication::processEvents();
        QVERIFY(wiz.grab().save(QDir(capDir).filePath(QStringLiteral("runenv_lxd_%1.png").arg(pair.second))));

        wiz.setSelectedRunEnvironment(ProjectRunEnvironment::QemuVm);
        QApplication::processEvents();
        QVERIFY(wiz.grab().save(QDir(capDir).filePath(QStringLiteral("runenv_qemu_%1.png").arg(pair.second))));
      }
      wiz.close();
      ThemeManager::instance().applyTheme(origTheme, false);
    }
  }
};

QTEST_MAIN(TestNewProjectWizardUx)
#include "test_new_project_wizard_ux.moc"
