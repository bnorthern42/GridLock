/**
 * @file test_launch_config_workflow_fixes.cpp
 * @brief Headless workflow regression tests for Run / Debug Configurations:
 *        parallel Build System selector & build_system override execution wiring,
 *        default-collapsed secondary drawers, deduplicated MPI row, inline delete Undo,
 *        and primary OK / top-level Debug footer CTAs.
 */

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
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
#include "core/project/BuildProfileManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/project/BeforeLaunchStepsWidget.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"

namespace {

bool writeTextFile(const QString& path, const QByteArray& content) {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

}  // namespace

class TestLaunchConfigWorkflowFixes : public QObject {
  Q_OBJECT

 private slots:
  void testParallelTemplatesExposeBuildSystemSelectorAndHonorBuildOverride() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());
    cm.setWorkspace(wsDir.path());
    cm.trustWorkspace(wsDir.path());
    QVERIFY(cm.isWorkspaceTrusted(wsDir.path()));

    // Create a dual-manifest workspace (Meson + CMake). Auto-detect prefers Meson over CMake.
    QVERIFY(writeTextFile(wsDir.filePath(QStringLiteral("meson.build")),
                          "project('dual_demo', 'cpp')\nexecutable('demo', 'main.cpp')\n"));
    QVERIFY(writeTextFile(wsDir.filePath(QStringLiteral("CMakeLists.txt")),
                          "cmake_minimum_required(VERSION 3.16)\nproject(dual_demo CXX)\n"
                          "add_executable(demo main.cpp)\n"));
    const QString srcFile = wsDir.filePath(QStringLiteral("main.cpp"));
    QVERIFY(writeTextFile(srcFile, "int main() { return 0; }\n"));

    QCOMPARE(gridlock::core::BuildProfileManager::detectBuildSystem(srcFile, wsDir.path()),
             gridlock::core::BuildToolKind::Meson);

    {
      gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
      dlg.show();
      QApplication::processEvents();

      auto* tabs = dlg.findChild<QTabWidget*>(QStringLiteral("launchConfigSectionTabs"));
      auto* buildTab = dlg.findChild<QWidget*>(QStringLiteral("launchConfigTabBuild"));
      auto* subtypeCombo = dlg.findChild<QComboBox*>(QStringLiteral("launchConfigNativeSubtypeCombo"));
      auto* infoLabel = dlg.findChild<QLabel*>(QStringLiteral("nativeProviderInfoLabel"));
      QVERIFY(tabs && buildTab && subtypeCombo && infoLabel);

      const QStringList parallelTemplates = {
          QStringLiteral("mpi_app"),
          QStringLiteral("openmp_app"),
          QStringLiteral("hybrid_mpi_openmp"),
          QStringLiteral("pthreads_app"),
      };
      for (const QString& tmplId : parallelTemplates) {
        dlg.addConfigurationFromTemplate(tmplId);
        tabs->setCurrentWidget(buildTab);
        QApplication::processEvents();
        QVERIFY2(subtypeCombo->isVisibleTo(&dlg),
                 qPrintable(QStringLiteral("Expected Build System selector visible for %1").arg(tmplId)));
        QVERIFY2(!infoLabel->text().contains(QStringLiteral("Registered build provider:"), Qt::CaseInsensitive),
                 qPrintable(QStringLiteral("Unexpected misleading banner for %1: %2")
                                .arg(tmplId, infoLabel->text())));

        const int cmakeIdx = subtypeCombo->findData(QStringLiteral("cmake"));
        QVERIFY(cmakeIdx >= 0);
        subtypeCombo->setCurrentIndex(cmakeIdx);
        QApplication::processEvents();
        QVERIFY2(infoLabel->text().contains(QStringLiteral("CMake"), Qt::CaseInsensitive),
                 qPrintable(QStringLiteral("Expected banner to mention CMake for %1, got: %2")
                                .arg(tmplId, infoLabel->text())));
      }

      // Accept with pthreads_app active and build_system = cmake persisted.
      dlg.accept();
    }

    const auto loaded = gridlock::core::LaunchConfigManager::instance().loadForWorkspace(wsDir.path());
    QVERIFY(loaded.size() >= 5);
    int matchedParallel = 0;
    for (const auto& cfg : loaded) {
      if (gridlock::core::LaunchConfigParallel::isParallelProviderId(cfg.providerId)) {
        ++matchedParallel;
        QCOMPARE(cfg.providerOptions.value(QStringLiteral("build_system")), QStringLiteral("cmake"));
      }
    }
    QCOMPARE(matchedParallel, 4);

    // Active parallel config with providerOptions["build_system"] = "cmake" must govern build execution!
    QCOMPARE(gridlock::core::BuildProfileManager::detectBuildSystem(srcFile, wsDir.path()),
             gridlock::core::BuildToolKind::CMake);

    QString buildErr;
    const auto spec = gridlock::core::BuildProfileManager::buildCommand(
        srcFile, wsDir.path(), gridlock::core::BuildProfile::Debug, QString(), &buildErr);
    QVERIFY2(!spec.isEmpty(), qPrintable(QStringLiteral("Build command unexpectedly empty: %1").arg(buildErr)));
    QCOMPARE(spec.buildSystem, gridlock::core::BuildToolKind::CMake);
    QCOMPARE(spec.providerId, QStringLiteral("cmake"));

    // Resetting Build System back to Auto-Detect ("native") restores Meson auto-detection.
    {
      gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
      dlg.show();
      QApplication::processEvents();
      auto* subtypeCombo = dlg.findChild<QComboBox*>(QStringLiteral("launchConfigNativeSubtypeCombo"));
      QVERIFY(subtypeCombo != nullptr);
      QCOMPARE(subtypeCombo->currentData().toString(), QStringLiteral("cmake"));
      const int autoIdx = subtypeCombo->findData(QStringLiteral("native"));
      QVERIFY(autoIdx >= 0);
      subtypeCombo->setCurrentIndex(autoIdx);
      dlg.accept();
    }

    const auto activeAfter = gridlock::core::LaunchConfigManager::instance().activeConfig(wsDir.path());
    QVERIFY(gridlock::core::LaunchConfigParallel::isParallelProviderId(activeAfter.providerId));
    QVERIFY(!activeAfter.providerOptions.contains(QStringLiteral("build_system")));
    QCOMPARE(gridlock::core::BuildProfileManager::detectBuildSystem(srcFile, wsDir.path()),
             gridlock::core::BuildToolKind::Meson);
  }

  void testSecondaryDrawersCollapsedByDefaultAndMpiRowDeduplicated() {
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

    auto* tabs = dlg.findChild<QTabWidget*>(QStringLiteral("launchConfigSectionTabs"));
    auto* instTab = dlg.findChild<QWidget*>(QStringLiteral("launchConfigTabInstrumentation"));
    auto* hpcToggle = dlg.findChild<QToolButton*>(QStringLiteral("launchConfigHpcToggle"));
    auto* hpcSection = dlg.findChild<QWidget*>(QStringLiteral("launchConfigHpcSection"));
    auto* beforeToggle = dlg.findChild<QToolButton*>(QStringLiteral("launchConfigBeforeLaunchToggle"));
    auto* beforeWidget = dlg.findChild<gridlock::ui::BeforeLaunchStepsWidget*>();
    auto* hpcRanksSpin = dlg.findChild<QSpinBox*>(QStringLiteral("launchConfigRanksSpin"));
    auto* hpcMpiArgsEdit = dlg.findChild<QLineEdit*>(QStringLiteral("launchConfigMpiArgsEdit"));
    auto* mpiGroup = dlg.findChild<QWidget*>(QStringLiteral("launchConfigMpiGroup"));
    auto* parallelRanksSpin = dlg.findChild<QSpinBox*>(QStringLiteral("launchConfigParallelRanksSpin"));
    QVERIFY(tabs && instTab && hpcToggle && hpcSection && beforeToggle && beforeWidget &&
            hpcRanksSpin && hpcMpiArgsEdit && mpiGroup && parallelRanksSpin);

    tabs->setCurrentWidget(instTab);
    QApplication::processEvents();

    // Secondary drawers start collapsed by default.
    QVERIFY(!hpcToggle->isChecked());
    QVERIFY(!hpcSection->isVisibleTo(&dlg));
    QVERIFY(!beforeToggle->isChecked());
    QVERIFY(!beforeWidget->isVisibleTo(&dlg));

    // Expanding HPC drawer on plain C/C++ config shows the HPC MPI row.
    hpcToggle->setChecked(true);
    QApplication::processEvents();
    QVERIFY(hpcSection->isVisibleTo(&dlg));
    QVERIFY(hpcRanksSpin->isVisibleTo(&dlg));
    QVERIFY(hpcMpiArgsEdit->isVisibleTo(&dlg));

    // Switching to MPI Application hides duplicate MPI row inside HPC while keeping sync intact.
    dlg.addConfigurationFromTemplate(QStringLiteral("mpi_app"));
    QApplication::processEvents();
    QVERIFY(hpcToggle->isChecked());
    QVERIFY(mpiGroup->isVisibleTo(&dlg));
    tabs->setCurrentWidget(instTab);
    QApplication::processEvents();
    QVERIFY(!hpcRanksSpin->isVisibleTo(&dlg));
    QVERIFY(!hpcMpiArgsEdit->isVisibleTo(&dlg));
    parallelRanksSpin->setValue(8);
    QCOMPARE(hpcRanksSpin->value(), 8);

    // Hybrid MPI + OpenMP also hides the duplicate HPC MPI row.
    dlg.addConfigurationFromTemplate(QStringLiteral("hybrid_mpi_openmp"));
    QApplication::processEvents();
    QVERIFY(mpiGroup->isVisibleTo(&dlg));
    tabs->setCurrentWidget(instTab);
    QApplication::processEvents();
    QVERIFY(!hpcRanksSpin->isVisibleTo(&dlg));
    QVERIFY(!hpcMpiArgsEdit->isVisibleTo(&dlg));

    // OpenMP Application (no MPI Execution Settings card) shows HPC MPI row again.
    dlg.addConfigurationFromTemplate(QStringLiteral("openmp_app"));
    QApplication::processEvents();
    QVERIFY(!mpiGroup->isVisibleTo(&dlg));
    tabs->setCurrentWidget(instTab);
    QApplication::processEvents();
    QVERIFY(hpcRanksSpin->isVisibleTo(&dlg));
    QVERIFY(hpcMpiArgsEdit->isVisibleTo(&dlg));
  }

  void testRemoveConfigurationInlineUndoRestoresExactConfigAndIndex() {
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
    auto* addBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigAddBtn"));
    auto* remBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigRemoveBtn"));
    auto* undoBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigUndoDeleteBtn"));
    auto* nameEdit = dlg.findChild<QLineEdit*>(QStringLiteral("launchConfigNameEdit"));
    auto* argsEdit = dlg.findChild<QLineEdit*>(QStringLiteral("launchConfigArgsEdit"));
    auto* statusLbl = dlg.findChild<QLabel*>(QStringLiteral("launchConfigStatusLabel"));
    QVERIFY(tree && addBtn && remBtn && undoBtn && nameEdit && argsEdit && statusLbl);

    auto countLeaves = [&]() {
      int total = 0;
      for (int g = 0; g < tree->topLevelItemCount(); ++g) {
        total += tree->topLevelItem(g)->childCount();
      }
      return total;
    };
    auto leafByConfigIndex = [&](int idx) -> QTreeWidgetItem* {
      for (int g = 0; g < tree->topLevelItemCount(); ++g) {
        auto* grp = tree->topLevelItem(g);
        for (int c = 0; c < grp->childCount(); ++c) {
          if (grp->child(c)->data(0, Qt::UserRole + 1).toInt() == idx) return grp->child(c);
        }
      }
      return nullptr;
    };

    QVERIFY(!undoBtn->isVisibleTo(&dlg));
    QVERIFY(!undoBtn->accessibleName().trimmed().isEmpty());

    nameEdit->setText(QStringLiteral("Alpha"));
    addBtn->click();
    nameEdit->setText(QStringLiteral("Beta"));
    argsEdit->setText(QStringLiteral("--beta-flag 42"));
    addBtn->click();
    nameEdit->setText(QStringLiteral("Gamma"));
    QCOMPARE(countLeaves(), 3);

    // Delete middle row (Beta) -> inline Undo button appears with status feedback.
    tree->setCurrentItem(leafByConfigIndex(1));
    QApplication::processEvents();
    remBtn->click();
    QApplication::processEvents();
    QCOMPARE(countLeaves(), 2);
    QVERIFY(undoBtn->isVisibleTo(&dlg));
    QVERIFY(statusLbl->text().contains(QStringLiteral("Beta")));

    // Click Undo -> exact config restored at original index 1.
    undoBtn->click();
    QApplication::processEvents();
    QCOMPARE(countLeaves(), 3);
    QVERIFY(tree->currentItem() != nullptr);
    QCOMPARE(tree->currentItem()->data(0, Qt::UserRole + 1).toInt(), 1);
    QCOMPARE(nameEdit->text(), QStringLiteral("Beta"));
    QCOMPARE(argsEdit->text(), QStringLiteral("--beta-flag 42"));
    QVERIFY(!undoBtn->isVisibleTo(&dlg));
    QVERIFY(statusLbl->text().contains(QStringLiteral("Restored")));

    // Removing down to 1 configuration disables the Remove button.
    remBtn->click();
    remBtn->click();
    QCOMPARE(countLeaves(), 1);
    QVERIFY(!remBtn->isEnabled());
  }

  void testFooterCtaHierarchyPrimaryOkAndTopLevelDebug() {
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

    auto* okBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigOkBtn"));
    auto* debugBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigDebugBtn"));
    auto* runBtn = dlg.findChild<QToolButton*>(QStringLiteral("launchConfigRunBtn"));
    QVERIFY(okBtn && debugBtn && runBtn);

    QVERIFY(!okBtn->accessibleName().trimmed().isEmpty());
    QVERIFY(!debugBtn->accessibleName().trimmed().isEmpty());
    QVERIFY(!runBtn->accessibleName().trimmed().isEmpty());
    QVERIFY(okBtn->isDefault());
    QVERIFY(debugBtn->isVisibleTo(&dlg));
    QVERIFY(!debugBtn->isDefault());

    const auto pal = gridlock::core::ThemeManager::activePalette();
    QVERIFY2(dlg.styleSheet().contains(QStringLiteral("QPushButton#launchConfigOkBtn")),
             "Expected primary styling rule for #launchConfigOkBtn");
    QVERIFY2(dlg.styleSheet().contains(pal.accentHex, Qt::CaseInsensitive),
             "Expected active theme accent color in dialog stylesheet");

    // Clicking top-level Debug directly requests LaunchDialogAction::Debug and accepts.
    debugBtn->click();
    QCOMPARE(dlg.requestedAction(), gridlock::ui::LaunchDialogAction::Debug);
    QCOMPARE(dlg.result(), static_cast<int>(QDialog::Accepted));
  }
};

QTEST_MAIN(TestLaunchConfigWorkflowFixes)
#include "test_launch_config_workflow_fixes.moc"
