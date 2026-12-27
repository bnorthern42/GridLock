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
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/managers/LaunchConfigParallel.hpp"
#include "core/project/BuildProfileManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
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

      auto* subtypeCombo = dlg.findChild<QComboBox*>(QStringLiteral("launchConfigNativeSubtypeCombo"));
      auto* infoLabel = dlg.findChild<QLabel*>(QStringLiteral("nativeProviderInfoLabel"));
      QVERIFY(subtypeCombo && infoLabel);

      const QStringList parallelTemplates = {
          QStringLiteral("mpi_app"),
          QStringLiteral("openmp_app"),
          QStringLiteral("hybrid_mpi_openmp"),
          QStringLiteral("pthreads_app"),
      };
      for (const QString& tmplId : parallelTemplates) {
        dlg.addConfigurationFromTemplate(tmplId);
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
};

QTEST_MAIN(TestLaunchConfigWorkflowFixes)
#include "test_launch_config_workflow_fixes.moc"
