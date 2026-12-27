/**
 * @file test_execution_target_ui.cpp
 * @brief Headless QtTest coverage for Run On execution target selection, contextual
 *        target settings widgets, Before Launch auto-steps, trust gating, and persistence
 *        inside LaunchConfigDialog.
 */
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/project/BeforeLaunchStepsWidget.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/dialogs/project/WorkspaceTrustBannerWidget.hpp"

class TestExecutionTargetUi : public QObject {
  Q_OBJECT

 private slots:
  void testRunOnSelectorContextualWidgetsBeforeLaunchAndPersistence() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cfgMgr = gridlock::core::ConfigManager::instance();
    cfgMgr.loadConfig();

    {
      gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
      dlg.show();
      QApplication::processEvents();

      auto* runOnCombo = dlg.findChild<QComboBox*>(QStringLiteral("launchConfigExecutionTargetCombo"));
      QVERIFY2(runOnCombo != nullptr, "LaunchConfigDialog must expose Run On selector combo");
      QVERIFY(runOnCombo->findData(QStringLiteral("local")) >= 0);
      QVERIFY(runOnCombo->findData(QStringLiteral("container")) >= 0);
      QVERIFY(runOnCombo->findData(QStringLiteral("lxd_lxc")) >= 0);
      QVERIFY(runOnCombo->findData(QStringLiteral("remote")) >= 0);

      // 1. Local Host hides execution target settings container (zero extra clutter).
      auto* execGroup = dlg.findChild<QWidget*>(QStringLiteral("launchConfigExecTargetGroup"));
      QVERIFY(execGroup != nullptr);
      QCOMPARE(runOnCombo->currentData().toString(), QStringLiteral("local"));
      QVERIFY2(execGroup->isHidden(), "Local Host must keep Execution Target settings hidden");

      // Shared untrusted banner is visible in untrusted workspace.
      auto* banner = dlg.findChild<gridlock::ui::WorkspaceTrustBannerWidget*>(
          QStringLiteral("launchConfigTrustBanner"));
      QVERIFY(banner != nullptr && !banner->isHidden());

      // 2. Switch to Container -> contextual settings shown; Dockerfile adds Before Launch step.
      runOnCombo->setCurrentIndex(runOnCombo->findData(QStringLiteral("container")));
      QApplication::processEvents();
      QVERIFY(!execGroup->isHidden());

      auto* srcModeCombo = dlg.findChild<QComboBox*>(QStringLiteral("containerTargetSourceModeCombo"));
      auto* imgEdit = dlg.findChild<QLineEdit*>(QStringLiteral("containerTargetImageEdit"));
      auto* probeBtn = dlg.findChild<QPushButton*>(QStringLiteral("containerTargetProbeBtn"));
      QVERIFY(srcModeCombo && imgEdit && probeBtn);
      QVERIFY2(!probeBtn->isEnabled(), "Container probe must be disabled in untrusted workspace");

      imgEdit->setText(QStringLiteral("gridlock-mpi:dev"));
      srcModeCombo->setCurrentIndex(srcModeCombo->findData(QStringLiteral("dockerfile")));
      QApplication::processEvents();

      auto* beforeWidget = dlg.findChild<gridlock::ui::BeforeLaunchStepsWidget*>();
      QVERIFY(beforeWidget != nullptr);
      auto hasStepKind = [&](const QString& kind) {
        for (const auto& s : beforeWidget->steps()) {
          if (s.kind == kind) return true;
        }
        return false;
      };
      QVERIFY2(hasStepKind(QStringLiteral("container_build")),
               "Dockerfile mode must insert Build Container Image step in Before Launch");

      // 3. Switch to LXD/LXC -> push toggle inserts Push Binary to LXD Instance step.
      runOnCombo->setCurrentIndex(runOnCombo->findData(QStringLiteral("lxd_lxc")));
      QApplication::processEvents();
      auto* lxdInstEdit = dlg.findChild<QLineEdit*>(QStringLiteral("lxdTargetInstanceEdit"));
      auto* lxdPushCheck = dlg.findChild<QCheckBox*>(QStringLiteral("lxdTargetPushBinaryCheck"));
      auto* lxdProbeBtn = dlg.findChild<QPushButton*>(QStringLiteral("lxdTargetProbeBtn"));
      QVERIFY(lxdInstEdit && lxdPushCheck && lxdProbeBtn);
      QVERIFY2(!lxdProbeBtn->isEnabled(), "LXD/LXC probe must be disabled in untrusted workspace");
      lxdInstEdit->setText(QStringLiteral("hpc-box"));
      lxdPushCheck->setChecked(true);
      QApplication::processEvents();
      QVERIFY2(hasStepKind(QStringLiteral("lxd_push")),
               "LXD push toggle must insert Push Binary to LXD Instance step");

      // 4. Switch to Remote -> SCP deploy inserts Deploy to Remote Host step; Test Connection trust-gated.
      runOnCombo->setCurrentIndex(runOnCombo->findData(QStringLiteral("remote")));
      QApplication::processEvents();
      auto* remHostEdit = dlg.findChild<QLineEdit*>(QStringLiteral("remoteTargetHostEdit"));
      auto* remUserEdit = dlg.findChild<QLineEdit*>(QStringLiteral("remoteTargetUserEdit"));
      auto* remDeployCombo = dlg.findChild<QComboBox*>(QStringLiteral("remoteTargetDeployCombo"));
      auto* remTestBtn = dlg.findChild<QPushButton*>(QStringLiteral("remoteTargetTestConnBtn"));
      QVERIFY(remHostEdit && remUserEdit && remDeployCombo && remTestBtn);
      QVERIFY2(!remTestBtn->isEnabled(), "Remote Test Connection must be disabled in untrusted workspace");

      remHostEdit->setText(QStringLiteral("compute01.hpc.local"));
      remUserEdit->setText(QStringLiteral("solver"));
      remDeployCombo->setCurrentIndex(remDeployCombo->findData(QStringLiteral("scp")));
      QApplication::processEvents();
      QVERIFY2(hasStepKind(QStringLiteral("remote_deploy")),
               "Remote SCP deploy must insert Deploy to Remote Host step");

      // Trust workspace -> Test Connection enables live.
      cfgMgr.trustWorkspace(wsDir.path());
      QApplication::processEvents();
      QVERIFY(banner->isHidden());
      QVERIFY(remTestBtn->isEnabled());

      dlg.accept();
    }

    // 5. Persisted remote execution target reloads cleanly.
    const auto reloaded = gridlock::core::LaunchConfigManager::instance().loadForWorkspace(wsDir.path());
    QVERIFY(!reloaded.isEmpty());
    QCOMPARE(reloaded.first().executionTarget.targetId, QStringLiteral("remote"));
    QCOMPARE(reloaded.first().executionTarget.remote.host, QStringLiteral("compute01.hpc.local"));
    QCOMPARE(reloaded.first().executionTarget.remote.user, QStringLiteral("solver"));
    QCOMPARE(reloaded.first().executionTarget.remote.deployMethod, QStringLiteral("scp"));
  }
};

QTEST_MAIN(TestExecutionTargetUi)
#include "test_execution_target_ui.moc"
