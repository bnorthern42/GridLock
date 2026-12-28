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
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/project/ProjectScaffolder.hpp"
#include "ui/dialogs/project/ProjectWizard.hpp"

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
};

QTEST_MAIN(TestNewProjectWizardUx)
#include "test_new_project_wizard_ux.moc"
