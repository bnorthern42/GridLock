/// @file test_caliper_presets.cpp
/// @brief Unit and widget tests for LLNL Caliper CALI_CONFIG presets, TOML persistence, and Execution Center controls.

#include <QComboBox>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/execution_control/EventPointRegistry.hpp"
#include "../../src/core/hpc/system/CaliperEnv.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/ui/docks/ExecutionControlDock.hpp"

class TestCaliperPresets : public QObject {
  Q_OBJECT

 private slots:
  void testApplyCaliperEnvAllPresets() {
    using gridlock::core::CaliperConfig;
    using gridlock::core::CaliperPreset;
    using gridlock::core::applyCaliperEnv;

    // 1. Off leaves env completely untouched.
    {
      QProcessEnvironment env;
      env.insert(QStringLiteral("EXISTING_VAR"), QStringLiteral("keep"));
      CaliperConfig cfg;
      cfg.preset = CaliperPreset::Off;
      cfg.outputFilePath = QStringLiteral("ignored.cali");
      applyCaliperEnv(env, cfg);
      QVERIFY(!env.contains(QStringLiteral("CALI_CONFIG")));
      QVERIFY(!env.contains(QStringLiteral("CALI_USE_OMPT")));
      QCOMPARE(env.value(QStringLiteral("EXISTING_VAR")), QStringLiteral("keep"));
    }

    // 2. runtime-report (with and without .cali spot output).
    {
      QProcessEnvironment env;
      CaliperConfig cfg;
      cfg.preset = CaliperPreset::RuntimeReport;
      applyCaliperEnv(env, cfg);
      QCOMPARE(env.value(QStringLiteral("CALI_CONFIG")),
               QStringLiteral("runtime-report,profile.mpi"));
      QVERIFY(!env.contains(QStringLiteral("CALI_USE_OMPT")));

      cfg.outputFilePath = QStringLiteral("/tmp/run.cali");
      applyCaliperEnv(env, cfg);
      QCOMPARE(env.value(QStringLiteral("CALI_CONFIG")),
               QStringLiteral("runtime-report,profile.mpi,spot(output=/tmp/run.cali)"));
    }

    // 3. runtime-profile.
    {
      QProcessEnvironment env;
      CaliperConfig cfg;
      cfg.preset = CaliperPreset::RuntimeProfile;
      applyCaliperEnv(env, cfg);
      QCOMPARE(env.value(QStringLiteral("CALI_CONFIG")), QStringLiteral("runtime-profile"));
      QVERIFY(!env.contains(QStringLiteral("CALI_USE_OMPT")));
    }

    // 4. openmp-report sets CALI_CONFIG and CALI_USE_OMPT=1.
    {
      QProcessEnvironment env;
      CaliperConfig cfg;
      cfg.preset = CaliperPreset::OpenMpReport;
      applyCaliperEnv(env, cfg);
      QCOMPARE(env.value(QStringLiteral("CALI_CONFIG")),
               QStringLiteral("openmp-report,show_threads=true,show_regions=false"));
      QCOMPARE(env.value(QStringLiteral("CALI_USE_OMPT")), QStringLiteral("1"));
    }

    // 5. Custom: appends spot(output=...) only when user did not already supply an explicit .cali / output= path.
    {
      QProcessEnvironment env;
      CaliperConfig cfg;
      cfg.preset = CaliperPreset::Custom;
      cfg.customConfig = QStringLiteral("runtime-report,mem.highwatermark");
      cfg.outputFilePath = QStringLiteral("auto.cali");
      applyCaliperEnv(env, cfg);
      QCOMPARE(env.value(QStringLiteral("CALI_CONFIG")),
               QStringLiteral("runtime-report,mem.highwatermark,spot(output=auto.cali)"));

      // Explicit user-supplied .cali path inside Custom must not be overwritten.
      cfg.customConfig = QStringLiteral("spot(output=/custom/explicit.cali),profile.mpi");
      cfg.outputFilePath = QStringLiteral("should_not_append.cali");
      applyCaliperEnv(env, cfg);
      QCOMPARE(env.value(QStringLiteral("CALI_CONFIG")),
               QStringLiteral("spot(output=/custom/explicit.cali),profile.mpi"));
    }
  }

  void testConfigManagerTomlRoundTripAndExecutionDockSync() {
    QTemporaryDir tmpCfg;
    QVERIFY(tmpCfg.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", tmpCfg.path().toUtf8());

    auto& cm = gridlock::core::ConfigManager::instance();
    cm.loadConfig();

    // Default must be Off.
    const auto initial = cm.caliperConfig();
    QCOMPARE(initial.preset, gridlock::core::CaliperPreset::Off);
    QVERIFY(initial.customConfig.isEmpty());
    QVERIFY(initial.outputFilePath.isEmpty());

    // Save and reload from disk TOML.
    gridlock::core::CaliperConfig saved;
    saved.preset = gridlock::core::CaliperPreset::OpenMpReport;
    saved.customConfig = QStringLiteral("hatchet-region-profile");
    saved.outputFilePath = QStringLiteral("/tmp/trace.cali");
    cm.saveCaliperConfig(saved);

    cm.loadConfig();
    const auto reloaded = cm.caliperConfig();
    QCOMPARE(reloaded.preset, gridlock::core::CaliperPreset::OpenMpReport);
    QCOMPARE(reloaded.customConfig, QStringLiteral("hatchet-region-profile"));
    QCOMPARE(reloaded.outputFilePath, QStringLiteral("/tmp/trace.cali"));

    // ExecutionControlDock loads persisted Caliper settings and persists UI changes.
    gridlock::core::execution::EventPointRegistry reg;
    gridlock::ui::ExecutionControlDock dock(&reg);
    QVERIFY(dock.caliperPresetCombo() != nullptr);
    QCOMPARE(dock.caliperPresetCombo()->currentText(), QStringLiteral("openmp-report"));
    QCOMPARE(dock.caliperOutputEdit()->text(), QStringLiteral("/tmp/trace.cali"));

    const int customIdx = dock.caliperPresetCombo()->findText(QStringLiteral("Custom"));
    QVERIFY(customIdx >= 0);
    dock.caliperPresetCombo()->setCurrentIndex(customIdx);
    QVERIFY(dock.caliperCustomEdit()->isEnabled());
    dock.caliperCustomEdit()->setText(QStringLiteral("runtime-report,alloc.region"));
    emit dock.caliperCustomEdit()->editingFinished();

    cm.loadConfig();
    QCOMPARE(cm.caliperConfig().preset, gridlock::core::CaliperPreset::Custom);
    QCOMPARE(cm.caliperConfig().customConfig, QStringLiteral("runtime-report,alloc.region"));

    if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
  }

  void testLdPreloadPresetsAndPersistence() {
    using gridlock::core::CaliperConfig;
    using gridlock::core::CaliperPreset;
    using gridlock::core::applyCaliperEnv;

    // 1. mpi-report (LD_PRELOAD) prepends libcaliper.so while preserving existing LD_PRELOAD.
    {
      QProcessEnvironment env;
      env.insert(QStringLiteral("LD_PRELOAD"), QStringLiteral("/usr/lib/libfoo.so:/usr/lib/libbar.so"));
      CaliperConfig cfg;
      cfg.preset = CaliperPreset::MpiReportPreload;
      cfg.preloadLibPath = QStringLiteral("/opt/caliper/lib/libcaliper.so");
      applyCaliperEnv(env, cfg);
      QCOMPARE(env.value(QStringLiteral("CALI_CONFIG")), QStringLiteral("mpi-report"));
      QCOMPARE(env.value(QStringLiteral("LD_PRELOAD")),
               QStringLiteral("/opt/caliper/lib/libcaliper.so:/usr/lib/libfoo.so:/usr/lib/libbar.so"));
    }

    // 2. callpath-sample-report (LD_PRELOAD) deduplicates when libcaliper.so is already present.
    {
      QProcessEnvironment env;
      env.insert(QStringLiteral("LD_PRELOAD"),
                 QStringLiteral("/usr/lib/libfoo.so:/opt/caliper/lib/libcaliper.so"));
      CaliperConfig cfg;
      cfg.preset = CaliperPreset::CallpathSampleReportPreload;
      cfg.preloadLibPath = QStringLiteral("/opt/caliper/lib/libcaliper.so");
      applyCaliperEnv(env, cfg);
      QCOMPARE(env.value(QStringLiteral("CALI_CONFIG")),
               QStringLiteral("callpath-sample-report"));
      QCOMPARE(env.value(QStringLiteral("LD_PRELOAD")),
               QStringLiteral("/usr/lib/libfoo.so:/opt/caliper/lib/libcaliper.so"));
    }

    // 3. ConfigManager round-trip persistence of preloadLibPath.
    QTemporaryDir tmpCfg;
    QVERIFY(tmpCfg.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", tmpCfg.path().toUtf8());

    auto& cm = gridlock::core::ConfigManager::instance();
    cm.loadConfig();
    CaliperConfig saved;
    saved.preset = CaliperPreset::MpiReportPreload;
    saved.preloadLibPath = QStringLiteral("/opt/caliper/lib64/libcaliper.so");
    cm.saveCaliperConfig(saved);

    cm.loadConfig();
    const auto reloaded = cm.caliperConfig();
    QCOMPARE(reloaded.preset, CaliperPreset::MpiReportPreload);
    QCOMPARE(reloaded.preloadLibPath, QStringLiteral("/opt/caliper/lib64/libcaliper.so"));

    if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
  }

  void testSidebarNavigationToCaliperProfilerAndOpenReport() {
    QTemporaryDir tmpCfg;
    QVERIFY(tmpCfg.isValid());
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", tmpCfg.path().toUtf8());

    auto& cm = gridlock::core::ConfigManager::instance();
    cm.loadConfig();

    gridlock::core::execution::EventPointRegistry reg;
    gridlock::ui::ExecutionControlDock dock(&reg);

    // Switch via left sidebar category to PROFILING -> Caliper Profiler.
    dock.selectCategory(gridlock::ui::ExecutionControlDock::SidebarCategory::CaliperProfiler);
    QCOMPARE(dock.activeCategory(),
             gridlock::ui::ExecutionControlDock::SidebarCategory::CaliperProfiler);
    QCOMPARE(dock.activePageHeading(), QStringLiteral("Caliper Profiler"));

    // Footer status badge is hidden when Off, visible when a preset is active.
    QVERIFY(dock.caliperFooterBadge() != nullptr);
    QVERIFY(!dock.caliperFooterBadge()->isVisible());

    const int rrIdx = dock.caliperPresetCombo()->findText(QStringLiteral("runtime-report"));
    QVERIFY(rrIdx >= 0);
    dock.caliperPresetCombo()->setCurrentIndex(rrIdx);
    QVERIFY(!dock.caliperFooterBadge()->isHidden());
    QVERIFY(dock.caliperFooterBadge()->text().contains(QStringLiteral("runtime-report")));
    QVERIFY(dock.caliperEnvSummaryLabel() != nullptr);
    QVERIFY(dock.caliperEnvSummaryLabel()->text().contains(QStringLiteral("CALI_CONFIG=runtime-report")));

    // Open in Caliper Report button enables when .cali file exists and emits signal.
    const QString caliPath = tmpCfg.filePath(QStringLiteral("sample.cali"));
    QFile f(caliPath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("dummy");
    f.close();

    QSignalSpy openSpy(&dock, &gridlock::ui::ExecutionControlDock::openCaliperReportRequested);
    dock.caliperOutputEdit()->setText(caliPath);
    QVERIFY(dock.caliperOpenReportButton() != nullptr);
    QVERIFY(dock.caliperOpenReportButton()->isEnabled());
    dock.caliperOpenReportButton()->click();
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(openSpy.takeFirst().at(0).toString(), caliPath);

    // Clicking the footer badge from another category jumps back to Caliper Profiler.
    dock.selectCategory(gridlock::ui::ExecutionControlDock::SidebarCategory::Breakpoints);
    QCOMPARE(dock.activeCategory(),
             gridlock::ui::ExecutionControlDock::SidebarCategory::Breakpoints);
    dock.caliperFooterBadge()->click();
    QCOMPARE(dock.activeCategory(),
             gridlock::ui::ExecutionControlDock::SidebarCategory::CaliperProfiler);

    if (prevCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
  }
};

QTEST_MAIN(TestCaliperPresets)
#include "test_caliper_presets.moc"
