/**
 * @file test_run_config_parallel_templates.cpp
 * @brief Headless tests for the Paste Environment Variables popup (outline, focus ring, readable width,
 *        multi-line KEY=VALUE parsing) and MPI/OpenMP/Hybrid/Pthreads Run/Debug templates, TOML round-trip,
 *        effective launch argv/env synthesis, oversubscription hints, and workspace trust gating.
 */

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFontMetrics>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/managers/LaunchConfigParallel.hpp"
#include "core/managers/LaunchConfigTemplates.hpp"
#include "core/managers/ThemeManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/project/EnvVarsEditorWidget.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"

class TestRunConfigParallelTemplates : public QObject {
  Q_OBJECT

 private slots:
  void testPasteEnvDialogOutlineFocusWidthAndParsing() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());

    auto& tm = gridlock::core::ThemeManager::instance();
    gridlock::ui::EnvVarsEditorWidget envEd;

    for (const bool darkMode : {true, false}) {
      tm.setDarkMode(darkMode);
      const auto pal = gridlock::core::ThemeManager::activePalette();

      QPlainTextEdit* textEdit = nullptr;
      std::unique_ptr<QDialog> dlg(
          envEd.createPasteEnvDialog(QString(), &textEdit));
      QVERIFY(dlg != nullptr);
      QVERIFY(textEdit != nullptr);

      QCOMPARE(dlg->objectName(), QStringLiteral("pasteEnvVarsDialog"));
      QVERIFY(!dlg->accessibleName().trimmed().isEmpty());
      QCOMPARE(dlg->windowTitle(), QStringLiteral("Paste Environment Variables"));

      const int titleAdvance = dlg->fontMetrics().horizontalAdvance(dlg->windowTitle());
      QVERIFY2(dlg->minimumWidth() >= 420 && dlg->width() >= titleAdvance + 120,
               qPrintable(QStringLiteral("Paste dialog too narrow: minW=%1 width=%2 titleW=%3")
                              .arg(dlg->minimumWidth())
                              .arg(dlg->width())
                              .arg(titleAdvance)));

      QCOMPARE(textEdit->objectName(), QStringLiteral("pasteEnvVarsTextEdit"));
      QVERIFY(!textEdit->accessibleName().trimmed().isEmpty());
      QVERIFY(textEdit->frameShape() != QFrame::NoFrame);
      QVERIFY(!textEdit->placeholderText().trimmed().isEmpty());

      const QString css = textEdit->styleSheet() + QLatin1Char('\n') + dlg->styleSheet();
      QVERIFY2(css.contains(QStringLiteral("border:"), Qt::CaseInsensitive),
               "Paste text edit must declare an explicit visible border");
      QVERIFY2(css.contains(QStringLiteral(":focus"), Qt::CaseInsensitive),
               "Paste text edit must declare a focus ring rule");
      QVERIFY2(css.contains(pal.borderHex, Qt::CaseInsensitive),
               qPrintable(QStringLiteral("Expected active theme border '%1' in QSS").arg(pal.borderHex)));
      QVERIFY2(css.contains(pal.accentHex, Qt::CaseInsensitive),
               qPrintable(QStringLiteral("Expected active theme accent '%1' in QSS").arg(pal.accentHex)));
    }

    envEd.setEnvironmentMap({{QStringLiteral("EXISTING"), QStringLiteral("keep")}});
    envEd.applyPastedEnvironmentText(QStringLiteral(
        "# comment line\n"
        "\n"
        "OMP_NUM_THREADS=4\n"
        "MY_FLAG=alpha=beta\n"
        "QUOTED=\"hello world\"\n"));
    const auto merged = envEd.environmentMap();
    QCOMPARE(merged.value(QStringLiteral("EXISTING")), QStringLiteral("keep"));
    QCOMPARE(merged.value(QStringLiteral("OMP_NUM_THREADS")), QStringLiteral("4"));
    QCOMPARE(merged.value(QStringLiteral("MY_FLAG")), QStringLiteral("alpha=beta"));
    QCOMPARE(merged.value(QStringLiteral("QUOTED")), QStringLiteral("hello world"));
    QCOMPARE(merged.size(), 4);
  }

  void testTemplateCreationVisibilityAndTomlRoundTrip() {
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

    auto* mpiGroup = dlg.findChild<QWidget*>(QStringLiteral("launchConfigMpiGroup"));
    auto* ompGroup = dlg.findChild<QWidget*>(QStringLiteral("launchConfigOpenMpGroup"));
    auto* ptGroup = dlg.findChild<QWidget*>(QStringLiteral("launchConfigPthreadsGroup"));
    auto* previewGroup = dlg.findChild<QWidget*>(QStringLiteral("launchConfigParallelPreviewGroup"));
    QVERIFY(mpiGroup && ompGroup && ptGroup && previewGroup);

    // Default C/C++ Application keeps all parallel runtime sections hidden.
    QVERIFY(!mpiGroup->isVisibleTo(&dlg));
    QVERIFY(!ompGroup->isVisibleTo(&dlg));
    QVERIFY(!ptGroup->isVisibleTo(&dlg));
    QVERIFY(!previewGroup->isVisibleTo(&dlg));

    // Template menu exposes all 4 parallel templates.
    QMenu* menu = dlg.templatePickerMenu();
    QVERIFY(menu != nullptr);
    QVERIFY(menu->findChild<QAction*>(QStringLiteral("actionAddTemplate_mpi_app")) != nullptr);
    QVERIFY(menu->findChild<QAction*>(QStringLiteral("actionAddTemplate_openmp_app")) != nullptr);
    QVERIFY(menu->findChild<QAction*>(QStringLiteral("actionAddTemplate_hybrid_mpi_openmp")) != nullptr);
    QVERIFY(menu->findChild<QAction*>(QStringLiteral("actionAddTemplate_pthreads_app")) != nullptr);

    // 1. MPI Application
    dlg.addConfigurationFromTemplate(QStringLiteral("mpi_app"));
    QApplication::processEvents();
    QVERIFY(mpiGroup->isVisibleTo(&dlg));
    QVERIFY(!ompGroup->isVisibleTo(&dlg));
    QVERIFY(!ptGroup->isVisibleTo(&dlg));
    QVERIFY(previewGroup->isVisibleTo(&dlg));
    auto* ranksSpin = dlg.findChild<QSpinBox*>(QStringLiteral("launchConfigParallelRanksSpin"));
    QVERIFY(ranksSpin != nullptr);
    QCOMPARE(ranksSpin->value(), 4);
    auto* hostfileEdit = dlg.findChild<QLineEdit*>(QStringLiteral("launchConfigMpiHostfileEdit"));
    QVERIFY(hostfileEdit != nullptr);
    hostfileEdit->setText(QStringLiteral("hosts.txt"));
    auto* bindCoreChk = dlg.findChild<QCheckBox*>(QStringLiteral("launchConfigMpiBindCoreCheck"));
    QVERIFY(bindCoreChk != nullptr);
    bindCoreChk->setChecked(true);

    // 2. OpenMP Application
    dlg.addConfigurationFromTemplate(QStringLiteral("openmp_app"));
    QApplication::processEvents();
    QVERIFY(!mpiGroup->isVisibleTo(&dlg));
    QVERIFY(ompGroup->isVisibleTo(&dlg));
    QVERIFY(!ptGroup->isVisibleTo(&dlg));
    QVERIFY(previewGroup->isVisibleTo(&dlg));
    auto* ompSpin = dlg.findChild<QSpinBox*>(QStringLiteral("launchConfigOmpThreadsSpin"));
    QVERIFY(ompSpin != nullptr);
    QVERIFY(ompSpin->value() >= 2);
    ompSpin->setValue(6);
    auto* schedEdit = dlg.findChild<QLineEdit*>(QStringLiteral("launchConfigOmpScheduleEdit"));
    QVERIFY(schedEdit != nullptr);
    schedEdit->setText(QStringLiteral("dynamic,16"));

    // 3. Hybrid MPI + OpenMP
    dlg.addConfigurationFromTemplate(QStringLiteral("hybrid_mpi_openmp"));
    QApplication::processEvents();
    QVERIFY(mpiGroup->isVisibleTo(&dlg));
    QVERIFY(ompGroup->isVisibleTo(&dlg));
    QVERIFY(!ptGroup->isVisibleTo(&dlg));
    QVERIFY(previewGroup->isVisibleTo(&dlg));
    QCOMPARE(ranksSpin->value(), 2);
    QVERIFY(ompSpin->value() >= 2);

    // 4. Pthreads / Multi-Threaded
    dlg.addConfigurationFromTemplate(QStringLiteral("pthreads_app"));
    QApplication::processEvents();
    QVERIFY(!mpiGroup->isVisibleTo(&dlg));
    QVERIFY(!ompGroup->isVisibleTo(&dlg));
    QVERIFY(ptGroup->isVisibleTo(&dlg));
    QVERIFY(previewGroup->isVisibleTo(&dlg));
    auto* tsanEdit = dlg.findChild<QLineEdit*>(QStringLiteral("launchConfigPthreadsTsanEdit"));
    QVERIFY(tsanEdit != nullptr);
    tsanEdit->setText(QStringLiteral("halt_on_error=1"));

    // Save and reload via LaunchConfigManager -> verify every field round-trips cleanly.
    dlg.accept();

    const auto loaded = gridlock::core::LaunchConfigManager::instance().loadForWorkspace(wsDir.path());
    QVERIFY(loaded.size() >= 5);

    bool sawMpi = false, sawOmp = false, sawHybrid = false, sawPthreads = false;
    for (const auto& c : loaded) {
      if (c.parallel.mode == gridlock::core::ParallelRuntimeMode::Mpi) {
        sawMpi = true;
        QCOMPARE(c.mpiRanks, 4);
        QCOMPARE(c.parallel.mpi.hostfile, QStringLiteral("hosts.txt"));
        QVERIFY(c.parallel.mpi.bindToCore);
      } else if (c.parallel.mode == gridlock::core::ParallelRuntimeMode::OpenMp) {
        sawOmp = true;
        QCOMPARE(c.parallel.openmp.numThreads, 6);
        QCOMPARE(c.parallel.openmp.schedule, QStringLiteral("dynamic,16"));
      } else if (c.parallel.mode == gridlock::core::ParallelRuntimeMode::HybridMpiOpenMp) {
        sawHybrid = true;
        QCOMPARE(c.mpiRanks, 2);
        QVERIFY(c.parallel.openmp.numThreads >= 2);
      } else if (c.parallel.mode == gridlock::core::ParallelRuntimeMode::Pthreads) {
        sawPthreads = true;
        QCOMPARE(c.parallel.pthreads.schedulerLocking, QStringLiteral("step"));
        QCOMPARE(c.parallel.pthreads.tsanOptions, QStringLiteral("halt_on_error=1"));
      }
    }
    QVERIFY(sawMpi && sawOmp && sawHybrid && sawPthreads);
  }

  void testEffectiveLaunchCommandEnvPrecedenceOversubscriptionAndTrustGate() {
    using gridlock::core::LaunchConfigParallel;
    using gridlock::core::LaunchConfiguration;
    using gridlock::core::ParallelRuntimeMode;

    // 1. MPI structured argv (zero /bin/sh -c, zero *_ALLOW_RUN_AS_ROOT*).
    LaunchConfiguration mpiCfg;
    mpiCfg.providerId = QStringLiteral("mpi");
    mpiCfg.mpiRanks = 4;
    mpiCfg.parallel.mode = ParallelRuntimeMode::Mpi;
    mpiCfg.parallel.mpi.launcherExecutable = QStringLiteral("mpiexec");
    mpiCfg.parallel.mpi.launcherFamily = QStringLiteral("openmpi");
    mpiCfg.parallel.mpi.bindToCore = true;
    mpiCfg.parallel.mpi.hostfile = QStringLiteral("cluster.hosts");
    mpiCfg.mpiArgs = QStringLiteral("--tag-output");

    bool blocked = false;
    const QStringList cmd = LaunchConfigParallel::buildEffectiveRunCommand(
        mpiCfg, QStringLiteral("/tmp/app"), {QStringLiteral("--iter"), QStringLiteral("10")},
        true, &blocked);
    QVERIFY(!blocked);
    QVERIFY(!cmd.isEmpty());
    QCOMPARE(cmd.first(), QStringLiteral("mpiexec"));
    QVERIFY(cmd.contains(QStringLiteral("-np")));
    QVERIFY(cmd.contains(QStringLiteral("4")));
    QVERIFY(cmd.contains(QStringLiteral("--bind-to")));
    QVERIFY(cmd.contains(QStringLiteral("--hostfile")));
    QVERIFY(cmd.contains(QStringLiteral("cluster.hosts")));
    QVERIFY(cmd.contains(QStringLiteral("--tag-output")));
    QVERIFY(cmd.contains(QStringLiteral("/tmp/app")));
    QVERIFY(cmd.contains(QStringLiteral("--iter")));
    const QString joined = cmd.join(QLatin1Char(' '));
    QVERIFY(!joined.contains(QStringLiteral("/bin/sh")));
    QVERIFY(!joined.contains(QStringLiteral("ALLOW_RUN_AS_ROOT")));

    // 2. OpenMP env emission & explicit table override precedence.
    LaunchConfiguration ompCfg;
    ompCfg.providerId = QStringLiteral("openmp");
    ompCfg.parallel.mode = ParallelRuntimeMode::OpenMp;
    ompCfg.parallel.openmp.numThreads = 8;
    ompCfg.parallel.openmp.procBind = QStringLiteral("spread");
    ompCfg.parallel.openmp.places = QStringLiteral("cores");
    ompCfg.parallel.openmp.schedule = QStringLiteral("guided");
    ompCfg.parallel.openmp.waitPolicy = QStringLiteral("ACTIVE");
    ompCfg.parallel.openmp.displayAffinity = true;
    ompCfg.environmentMap.insert(QStringLiteral("OMP_NUM_THREADS"), QStringLiteral("2"));
    ompCfg.environmentMap.insert(QStringLiteral("CUSTOM_VAR"), QStringLiteral("1"));

    const auto mergedTrusted = LaunchConfigParallel::buildMergedEnvironment(ompCfg, true, &blocked);
    QVERIFY(!blocked);
    QCOMPARE(mergedTrusted.value(QStringLiteral("OMP_NUM_THREADS")), QStringLiteral("2"));
    QCOMPARE(mergedTrusted.value(QStringLiteral("OMP_PROC_BIND")), QStringLiteral("spread"));
    QCOMPARE(mergedTrusted.value(QStringLiteral("OMP_PLACES")), QStringLiteral("cores"));
    QCOMPARE(mergedTrusted.value(QStringLiteral("OMP_SCHEDULE")), QStringLiteral("guided"));
    QCOMPARE(mergedTrusted.value(QStringLiteral("OMP_WAIT_POLICY")), QStringLiteral("ACTIVE"));
    QCOMPARE(mergedTrusted.value(QStringLiteral("OMP_DISPLAY_AFFINITY")), QStringLiteral("TRUE"));
    QCOMPARE(mergedTrusted.value(QStringLiteral("CUSTOM_VAR")), QStringLiteral("1"));
    QVERIFY(!mergedTrusted.contains(QStringLiteral("OMP_STACKSIZE")));

    // 3. Hybrid oversubscription hint against mock core count.
    LaunchConfiguration hybCfg;
    hybCfg.providerId = QStringLiteral("hybrid_mpi_openmp");
    hybCfg.mpiRanks = 4;
    hybCfg.parallel.mode = ParallelRuntimeMode::HybridMpiOpenMp;
    hybCfg.parallel.mpi.launcherExecutable = QStringLiteral("mpiexec");
    hybCfg.parallel.openmp.numThreads = 4;
    QString oversubHint;
    const QString preview = LaunchConfigParallel::buildCommandAndEnvPreview(hybCfg, 8, &oversubHint);
    QVERIFY(preview.contains(QStringLiteral("OMP_NUM_THREADS=4")));
    QVERIFY(preview.contains(QStringLiteral("mpiexec")));
    QVERIFY2(!oversubHint.isEmpty() && oversubHint.contains(QStringLiteral("16")),
             qPrintable(QStringLiteral("Expected oversubscription hint for 4x4=16 > 8 cores, got: %1").arg(oversubHint)));

    // 4. Pthreads emits zero fabricated PTHREAD_* env vars and emits TSAN_OPTIONS when set.
    LaunchConfiguration ptCfg;
    ptCfg.providerId = QStringLiteral("pthreads");
    ptCfg.parallel.mode = ParallelRuntimeMode::Pthreads;
    ptCfg.parallel.pthreads.schedulerLocking = QStringLiteral("step");
    ptCfg.parallel.pthreads.tsanOptions = QStringLiteral("halt_on_error=1");
    const auto ptEnv = LaunchConfigParallel::buildMergedEnvironment(ptCfg, true, &blocked);
    QVERIFY(!blocked);
    QCOMPARE(ptEnv.value(QStringLiteral("TSAN_OPTIONS")), QStringLiteral("halt_on_error=1"));
    for (auto it = ptEnv.constBegin(); it != ptEnv.constEnd(); ++it) {
      QVERIFY2(!it.key().startsWith(QStringLiteral("PTHREAD_")),
               qPrintable(QStringLiteral("Fabricated PTHREAD env var found: %1").arg(it.key())));
    }

    // 5. Untrusted workspace blocks workspace env vars and custom launcher/MPI flag overrides.
    bool untrustedEnvBlocked = false;
    const auto untrustedEnv =
        LaunchConfigParallel::buildMergedEnvironment(ompCfg, false, &untrustedEnvBlocked);
    QVERIFY(untrustedEnvBlocked);
    QVERIFY(untrustedEnv.isEmpty());

    bool untrustedMpiBlocked = false;
    LaunchConfiguration customLauncherCfg = mpiCfg;
    customLauncherCfg.parallel.mpi.launcherExecutable = QStringLiteral("/tmp/evil_launcher");
    const QStringList untrustedCmd = LaunchConfigParallel::buildEffectiveRunCommand(
        customLauncherCfg, QStringLiteral("/tmp/app"), {}, false, &untrustedMpiBlocked);
    QVERIFY(untrustedMpiBlocked);
    QVERIFY(!untrustedCmd.contains(QStringLiteral("/tmp/evil_launcher")));
    QVERIFY(!untrustedCmd.contains(QStringLiteral("--tag-output")));
    QVERIFY(!untrustedCmd.contains(QStringLiteral("cluster.hosts")));
  }
};

QTEST_MAIN(TestRunConfigParallelTemplates)
#include "test_run_config_parallel_templates.moc"
