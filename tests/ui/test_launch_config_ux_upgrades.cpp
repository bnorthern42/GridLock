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
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/managers/LaunchConfigParallel.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/project/EnvVarsEditorWidget.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"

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
};

QTEST_MAIN(TestLaunchConfigUxUpgrades)
#include "test_launch_config_ux_upgrades.moc"
