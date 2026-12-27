/**
 * @file test_launch_config_ux_upgrades.cpp
 * @brief Headless Red-Green TDD tests for Run / Debug Configurations UX upgrades:
 *        keyboard template picker handoff, live inline validation badges, parallel
 *        Reset to Template Defaults, tabbed secondary sections, and grouped sidebar.
 */

#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/managers/LaunchConfigParallel.hpp"
#include "core/managers/ThemeManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/project/EnvVarsEditorWidget.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/dialogs/project/ProjectDialogStyle.hpp"

class TestLaunchConfigUxUpgrades : public QObject {
  Q_OBJECT

 private slots:
  void testTemplateSearchKeyboardHandoffCreatesHybridWithoutClick() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());
    cm.setWorkspace(wsDir.path());

    gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
    dlg.show();
    QApplication::processEvents();

    QMenu* tmplMenu = dlg.templatePickerMenu();
    QVERIFY(tmplMenu != nullptr);
    auto* searchEdit = tmplMenu->findChild<QLineEdit*>(QStringLiteral("launchConfigTemplateSearchEdit"));
    auto* providerCombo = dlg.findChild<QComboBox*>(QStringLiteral("launchConfigProviderCombo"));
    QVERIFY(searchEdit && providerCombo);

    // Filter to "hyb", press Down then Return -> Hybrid MPI + OpenMP created with zero mouse clicks.
    searchEdit->setText(QStringLiteral("hyb"));
    QApplication::processEvents();
    QTest::keyClick(searchEdit, Qt::Key_Down);
    QApplication::processEvents();
    QAction* active = tmplMenu->activeAction();
    QVERIFY2(active != nullptr && active->data().toString() == QStringLiteral("hybrid_mpi_openmp"),
             qPrintable(QStringLiteral("Expected active template action 'hybrid_mpi_openmp', got '%1'")
                            .arg(active ? active->data().toString() : QStringLiteral("<null>"))));

    QTest::keyClick(searchEdit, Qt::Key_Return);
    QApplication::processEvents();
    QCOMPARE(providerCombo->currentData().toString(), QStringLiteral("hybrid_mpi_openmp"));

    // Escape on search edit must NOT close the parent dialog.
    QTest::keyClick(searchEdit, Qt::Key_Escape);
    QApplication::processEvents();
    QVERIFY(dlg.isVisible());
  }

  void testLiveInlineValidationHintsAcrossNameContainerLxdAndRemote() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());
    cm.setWorkspace(wsDir.path());

    gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
    dlg.show();
    QApplication::processEvents();

    // 1. Blank configuration Name triggers inline hint and clears on valid input.
    auto* nameEdit = dlg.findChild<QLineEdit*>(QStringLiteral("launchConfigNameEdit"));
    auto* nameHint = dlg.findChild<QLabel*>(QStringLiteral("launchConfigNameValidationHint"));
    QVERIFY(nameEdit && nameHint);
    QVERIFY(!nameHint->isVisibleTo(&dlg));

    nameEdit->setText(QStringLiteral("   "));
    QApplication::processEvents();
    QVERIFY(nameHint->isVisibleTo(&dlg));
    QVERIFY(nameHint->text().contains(QStringLiteral("Required"), Qt::CaseInsensitive));
    QCOMPARE(nameHint->property("inlineValidation").toString(), QStringLiteral("error"));

    nameEdit->setText(QStringLiteral("Valid Config"));
    QApplication::processEvents();
    QVERIFY(!nameHint->isVisibleTo(&dlg));

    // 2. Container mode: blank Image triggers inline hint; valid image clears it; invalid port triggers hint.
    auto* runOnCombo = dlg.findChild<QComboBox*>(QStringLiteral("launchConfigExecutionTargetCombo"));
    QVERIFY(runOnCombo != nullptr);
    runOnCombo->setCurrentIndex(runOnCombo->findData(QStringLiteral("container")));
    QApplication::processEvents();

    auto* imgEdit = dlg.findChild<QLineEdit*>(QStringLiteral("containerTargetImageEdit"));
    auto* imgHint = dlg.findChild<QLabel*>(QStringLiteral("containerTargetImageValidationHint"));
    auto* portsEdit = dlg.findChild<QLineEdit*>(QStringLiteral("containerTargetPortsEdit"));
    auto* portsHint = dlg.findChild<QLabel*>(QStringLiteral("containerTargetPortsValidationHint"));
    QVERIFY(imgEdit && imgHint && portsEdit && portsHint);

    imgEdit->clear();
    QApplication::processEvents();
    QVERIFY(imgHint->isVisibleTo(&dlg));
    QVERIFY(imgHint->text().contains(QStringLiteral("Required"), Qt::CaseInsensitive));

    imgEdit->setText(QStringLiteral("ubuntu:24.04"));
    QApplication::processEvents();
    QVERIFY(!imgHint->isVisibleTo(&dlg));

    portsEdit->setText(QStringLiteral("99999:80"));
    QApplication::processEvents();
    QVERIFY(portsHint->isVisibleTo(&dlg));
    QVERIFY(portsHint->text().contains(QStringLiteral("Invalid"), Qt::CaseInsensitive));

    portsEdit->setText(QStringLiteral("2345:2345"));
    QApplication::processEvents();
    QVERIFY(!portsHint->isVisibleTo(&dlg));

    // 3. LXD/LXC mode: blank Instance Name triggers inline hint and clears on input.
    runOnCombo->setCurrentIndex(runOnCombo->findData(QStringLiteral("lxd_lxc")));
    QApplication::processEvents();
    auto* instEdit = dlg.findChild<QLineEdit*>(QStringLiteral("lxdTargetInstanceEdit"));
    auto* instHint = dlg.findChild<QLabel*>(QStringLiteral("lxdTargetInstanceValidationHint"));
    QVERIFY(instEdit && instHint);

    instEdit->clear();
    QApplication::processEvents();
    QVERIFY(instHint->isVisibleTo(&dlg));
    QVERIFY(instHint->text().contains(QStringLiteral("Required"), Qt::CaseInsensitive));

    instEdit->setText(QStringLiteral("hpc-node-01"));
    QApplication::processEvents();
    QVERIFY(!instHint->isVisibleTo(&dlg));

    // 4. Remote mode: blank Host triggers inline hint and clears on input.
    runOnCombo->setCurrentIndex(runOnCombo->findData(QStringLiteral("remote")));
    QApplication::processEvents();
    auto* hostEdit = dlg.findChild<QLineEdit*>(QStringLiteral("remoteTargetHostEdit"));
    auto* hostHint = dlg.findChild<QLabel*>(QStringLiteral("remoteTargetHostValidationHint"));
    QVERIFY(hostEdit && hostHint);

    hostEdit->clear();
    QApplication::processEvents();
    QVERIFY(hostHint->isVisibleTo(&dlg));
    QVERIFY(hostHint->text().contains(QStringLiteral("Required"), Qt::CaseInsensitive));

    hostEdit->setText(QStringLiteral("cluster.example.edu"));
    QApplication::processEvents();
    QVERIFY(!hostHint->isVisibleTo(&dlg));
  }

  void testParallelResetToTemplateDefaultsPreservesGeneralAndCustomEnv() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());
    cm.setWorkspace(wsDir.path());

    gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
    dlg.show();
    QApplication::processEvents();

    dlg.addConfigurationFromTemplate(QStringLiteral("hybrid_mpi_openmp"));
    QApplication::processEvents();

    auto* nameEdit = dlg.findChild<QLineEdit*>(QStringLiteral("launchConfigNameEdit"));
    auto* targetCombo = dlg.findChild<QComboBox*>(QStringLiteral("launchConfigTargetCombo"));
    auto* envEditor = dlg.findChild<gridlock::ui::EnvVarsEditorWidget*>();
    auto* ranksSpin = dlg.findChild<QSpinBox*>(QStringLiteral("launchConfigParallelRanksSpin"));
    auto* ompSpin = dlg.findChild<QSpinBox*>(QStringLiteral("launchConfigOmpThreadsSpin"));
    auto* ompBindCombo = dlg.findChild<QComboBox*>(QStringLiteral("launchConfigOmpProcBindCombo"));
    auto* resetBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigParallelResetBtn"));
    QVERIFY(nameEdit && targetCombo && envEditor && ranksSpin && ompSpin && ompBindCombo && resetBtn);
    QVERIFY(!resetBtn->accessibleName().trimmed().isEmpty());

    // Customize general fields, custom env var, and parallel fields.
    nameEdit->setText(QStringLiteral("Custom Hybrid Solver"));
    targetCombo->setCurrentText(QStringLiteral("./build/hybrid_solver"));
    envEditor->setEnvironmentMap({{QStringLiteral("FOO"), QStringLiteral("bar")}});
    ranksSpin->setValue(12);
    ompSpin->setValue(16);
    ompBindCombo->setCurrentIndex(ompBindCombo->findData(QStringLiteral("spread")));
    QApplication::processEvents();

    resetBtn->click();
    QApplication::processEvents();

    // Parallel fields revert to Hybrid MPI + OpenMP defaults (2 ranks, 2 threads, close, cores).
    QCOMPARE(ranksSpin->value(), 2);
    QCOMPARE(ompSpin->value(), 2);
    QCOMPARE(ompBindCombo->currentData().toString(), QStringLiteral("close"));

    // General fields and custom env remain completely intact.
    QCOMPARE(nameEdit->text(), QStringLiteral("Custom Hybrid Solver"));
    QCOMPARE(targetCombo->currentText(), QStringLiteral("./build/hybrid_solver"));
    QCOMPARE(envEditor->environmentMap().value(QStringLiteral("FOO")), QStringLiteral("bar"));
  }

  void testSectionTabsContextualVisibilityFallbackFocusAnd1280x720Fit() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());
    cm.setWorkspace(wsDir.path());

    // QTabBar::tab:focus rule must exist across both dark and light themes with accentHex.
    auto& tm = gridlock::core::ThemeManager::instance();
    for (const bool darkMode : {true, false}) {
      tm.setDarkMode(darkMode);
      const auto pal = gridlock::core::ThemeManager::activePalette();
      const QString css = gridlock::ui::workstationDialogStyleSheet();
      QVERIFY2(css.contains(QStringLiteral("QTabBar::tab:focus")),
               "Shared dialog stylesheet must define QTabBar::tab:focus");
      QVERIFY2(css.contains(pal.accentHex, Qt::CaseInsensitive),
               "Shared dialog stylesheet must use active theme accentHex");
    }

    gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
    dlg.resize(1040, 680);
    dlg.show();
    QApplication::processEvents();

    auto* tabs = dlg.findChild<QTabWidget*>(QStringLiteral("launchConfigSectionTabs"));
    auto* runOnCombo = dlg.findChild<QComboBox*>(QStringLiteral("launchConfigExecutionTargetCombo"));
    auto* providerCombo = dlg.findChild<QComboBox*>(QStringLiteral("launchConfigProviderCombo"));
    QVERIFY(tabs && runOnCombo && providerCombo);
    QVERIFY(!tabs->accessibleName().trimmed().isEmpty());
    QVERIFY(dlg.width() <= 1280 && dlg.height() <= 720);

    auto tabIndexByObj = [&](const QString& objName) {
      for (int i = 0; i < tabs->count(); ++i) {
        if (tabs->widget(i) && tabs->widget(i)->objectName() == objName) return i;
      }
      return -1;
    };
    const int genIdx = tabIndexByObj(QStringLiteral("launchConfigTabGeneral"));
    const int buildIdx = tabIndexByObj(QStringLiteral("launchConfigTabBuild"));
    const int parIdx = tabIndexByObj(QStringLiteral("launchConfigTabParallel"));
    const int execIdx = tabIndexByObj(QStringLiteral("launchConfigTabExecTarget"));
    const int instIdx = tabIndexByObj(QStringLiteral("launchConfigTabInstrumentation"));
    QVERIFY(genIdx >= 0 && buildIdx >= 0 && parIdx >= 0 && execIdx >= 0 && instIdx >= 0);

    // Default plain C/C++ + Local Host hides Parallel Runtime and Execution Target tabs.
    QVERIFY(tabs->isTabVisible(genIdx));
    QVERIFY(tabs->isTabVisible(buildIdx));
    QVERIFY(!tabs->isTabVisible(parIdx));
    QVERIFY(!tabs->isTabVisible(execIdx));
    QVERIFY(tabs->isTabVisible(instIdx));

    // Adding an MPI config shows Parallel Runtime tab; switching Type back to native hides it and falls back cleanly.
    dlg.addConfigurationFromTemplate(QStringLiteral("mpi_app"));
    QApplication::processEvents();
    QVERIFY(tabs->isTabVisible(parIdx));
    QCOMPARE(tabs->currentIndex(), parIdx);

    providerCombo->setCurrentIndex(providerCombo->findData(QStringLiteral("native")));
    QApplication::processEvents();
    QVERIFY(!tabs->isTabVisible(parIdx));
    QVERIFY(tabs->isTabVisible(tabs->currentIndex()));

    // Switching Run On to Container shows Execution Target tab; switching back to Local hides it safely.
    runOnCombo->setCurrentIndex(runOnCombo->findData(QStringLiteral("container")));
    QApplication::processEvents();
    QVERIFY(tabs->isTabVisible(execIdx));
    QCOMPARE(tabs->currentIndex(), execIdx);

    runOnCombo->setCurrentIndex(runOnCombo->findData(QStringLiteral("local")));
    QApplication::processEvents();
    QVERIFY(!tabs->isTabVisible(execIdx));
    QVERIFY(tabs->isTabVisible(tabs->currentIndex()));
  }

  void testGroupedSidebarHeadersSearchHidesEmptyGroupsAndUndoRestoresGroup() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());
    cm.setWorkspace(wsDir.path());

    gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
    dlg.show();
    QApplication::processEvents();

    auto* tree = dlg.findChild<QTreeWidget*>(QStringLiteral("launchConfigTree"));
    auto* filterEdit = dlg.findChild<QLineEdit*>(QStringLiteral("launchConfigFilterEdit"));
    auto* nameEdit = dlg.findChild<QLineEdit*>(QStringLiteral("launchConfigNameEdit"));
    auto* remBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigRemoveBtn"));
    auto* undoBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigUndoDeleteBtn"));
    QVERIFY(tree && filterEdit && nameEdit && remBtn && undoBtn);
    QVERIFY(!tree->accessibleName().trimmed().isEmpty());

    nameEdit->setText(QStringLiteral("AlphaCpp"));
    dlg.addConfigurationFromTemplate(QStringLiteral("mpi_app"));
    nameEdit->setText(QStringLiteral("RankSolver"));
    dlg.addConfigurationFromTemplate(QStringLiteral("cargo"));
    nameEdit->setText(QStringLiteral("RustKernel"));
    QApplication::processEvents();

    auto findGroupItem = [&](const QString& groupTitle) -> QTreeWidgetItem* {
      for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = tree->topLevelItem(i);
        if (item && item->text(0) == groupTitle) return item;
      }
      return nullptr;
    };

    QTreeWidgetItem* cppGroup = findGroupItem(QStringLiteral("C/C++ Application"));
    QTreeWidgetItem* mpiGroup = findGroupItem(QStringLiteral("MPI Application"));
    QTreeWidgetItem* rustGroup = findGroupItem(QStringLiteral("Rust (Cargo)"));
    QVERIFY(cppGroup && mpiGroup && rustGroup);
    QVERIFY(!(cppGroup->flags() & Qt::ItemIsSelectable));
    QVERIFY(!(mpiGroup->flags() & Qt::ItemIsSelectable));
    QCOMPARE(mpiGroup->childCount(), 1);

    // Search hides non-matching items and empty groups automatically.
    filterEdit->setText(QStringLiteral("RankSolver"));
    QApplication::processEvents();
    QVERIFY(!mpiGroup->isHidden());
    QVERIFY(cppGroup->isHidden());
    QVERIFY(rustGroup->isHidden());

    filterEdit->clear();
    QApplication::processEvents();
    QVERIFY(!cppGroup->isHidden());
    QVERIFY(!mpiGroup->isHidden());
    QVERIFY(!rustGroup->isHidden());

    // Delete RankSolver -> MPI group disappears; Undo restores RankSolver inside MPI Application group.
    tree->setCurrentItem(mpiGroup->child(0));
    QApplication::processEvents();
    QCOMPARE(nameEdit->text(), QStringLiteral("RankSolver"));

    remBtn->click();
    QApplication::processEvents();
    QVERIFY(findGroupItem(QStringLiteral("MPI Application")) == nullptr);
    QVERIFY(undoBtn->isVisibleTo(&dlg));

    undoBtn->click();
    QApplication::processEvents();
    QTreeWidgetItem* restoredMpiGroup = findGroupItem(QStringLiteral("MPI Application"));
    QVERIFY(restoredMpiGroup != nullptr);
    QCOMPARE(restoredMpiGroup->childCount(), 1);
    QVERIFY(restoredMpiGroup->isExpanded());
    QCOMPARE(tree->currentItem(), restoredMpiGroup->child(0));
    QCOMPARE(nameEdit->text(), QStringLiteral("RankSolver"));
    QVERIFY(!undoBtn->isVisibleTo(&dlg));
  }
};

QTEST_MAIN(TestLaunchConfigUxUpgrades)
#include "test_launch_config_ux_upgrades.moc"
