/**
 * @file test_launch_config_async_probes_and_a11y.cpp
 * @brief Headless tests verifying async Container & LXD/LXC probes (busy state, cancel, fallback,
 *        destructor safety via MockProcessRunner) and complete WCAG 4.1.2 accessible names across
 *        every interactive widget in Run / Debug Configurations and its embedded panels.
 */

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>

#include <memory>

#include "core/managers/ConfigManager.hpp"
#include "core/process/MockProcessRunner.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/project/ContainerTargetSettingsWidget.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/dialogs/project/LxdLxcTargetSettingsWidget.hpp"

using gridlock::core::process::MockProcessRunner;
using gridlock::core::process::ProcessResult;

class TestLaunchConfigAsyncProbesAndA11y : public QObject {
  Q_OBJECT

 private slots:
  void testContainerAsyncProbeLifecycleCancelFallbackAndDestructor() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());

    MockProcessRunner mock;
    mock.setDefaultWorkspaceTrusted(true);
    mock.setDeferAsyncCompletion(true);

    gridlock::ui::ContainerTargetSettingsWidget w;
    w.setWorkspaceRoot(wsDir.path());
    w.setWorkspaceTrusted(true);
    w.setProcessRunner(&mock);

    auto* probeBtn = w.findChild<QPushButton*>(QStringLiteral("containerTargetProbeBtn"));
    auto* cancelBtn = w.findChild<QPushButton*>(QStringLiteral("containerTargetCancelProbeBtn"));
    auto* badge = w.findChild<QLabel*>(QStringLiteral("containerTargetAvailBadge"));
    QVERIFY(probeBtn && cancelBtn && badge);
    QVERIFY(probeBtn->isEnabled());
    QVERIFY(!cancelBtn->isVisibleTo(&w));

    // 1. Trigger Probe -> returns immediately in busy state.
    probeBtn->click();
    QVERIFY(!probeBtn->isEnabled());
    QVERIFY(cancelBtn->isVisibleTo(&w));
    QCOMPARE(badge->text(), QStringLiteral("Probing..."));
    QCOMPARE(mock.pendingAsyncCount(), 1);
    QCOMPARE(mock.recordedRequests().last().program, QStringLiteral("docker"));

    // 2. Click Cancel -> cancels handle and restores idle UI.
    cancelBtn->click();
    QCOMPARE(mock.pendingAsyncCount(), 0);
    QVERIFY(probeBtn->isEnabled());
    QVERIFY(!cancelBtn->isVisibleTo(&w));
    QCOMPARE(badge->text(), QStringLiteral("Canceled"));

    // 3. Probe again in Auto mode: docker fails -> falls back asynchronously to podman -> succeeds.
    probeBtn->click();
    QCOMPARE(mock.pendingAsyncCount(), 1);
    ProcessResult dockerFail;
    dockerFail.started = false;
    dockerFail.exitCode = -1;
    QVERIFY(mock.completeNextAsync(dockerFail));
    QCOMPARE(mock.pendingAsyncCount(), 1);
    QCOMPARE(mock.recordedRequests().last().program, QStringLiteral("podman"));

    ProcessResult podmanOk;
    podmanOk.started = true;
    podmanOk.exitCode = 0;
    podmanOk.exitStatus = QProcess::NormalExit;
    podmanOk.stdoutBytes = QByteArrayLiteral("podman version 5.2.0\n");
    QVERIFY(mock.completeNextAsync(podmanOk));
    QCOMPARE(mock.pendingAsyncCount(), 0);
    QVERIFY(probeBtn->isEnabled());
    QVERIFY(!cancelBtn->isVisibleTo(&w));
    QCOMPARE(badge->text(), QStringLiteral("Ready (podman)"));

    // 4. Destroy widget while probe is in flight -> cancels cleanly with zero UAF.
    {
      auto transient = std::make_unique<gridlock::ui::ContainerTargetSettingsWidget>();
      transient->setWorkspaceRoot(wsDir.path());
      transient->setWorkspaceTrusted(true);
      transient->setProcessRunner(&mock);
      auto* tProbe = transient->findChild<QPushButton*>(QStringLiteral("containerTargetProbeBtn"));
      QVERIFY(tProbe != nullptr);
      tProbe->click();
      QCOMPARE(mock.pendingAsyncCount(), 1);
    }
    QCOMPARE(mock.pendingAsyncCount(), 0);
  }

  void testLxdLxcAsyncProbeLifecycleCancelAndDestructor() {
    QTemporaryDir wsDir;
    QVERIFY(wsDir.isValid());

    MockProcessRunner mock;
    mock.setDefaultWorkspaceTrusted(true);
    mock.setDeferAsyncCompletion(true);

    gridlock::ui::LxdLxcTargetSettingsWidget w;
    w.setWorkspaceRoot(wsDir.path());
    w.setWorkspaceTrusted(true);
    w.setProcessRunner(&mock);

    auto* probeBtn = w.findChild<QPushButton*>(QStringLiteral("lxdTargetProbeBtn"));
    auto* cancelBtn = w.findChild<QPushButton*>(QStringLiteral("lxdTargetCancelProbeBtn"));
    auto* badge = w.findChild<QLabel*>(QStringLiteral("lxdTargetAvailBadge"));
    QVERIFY(probeBtn && cancelBtn && badge);
    QVERIFY(probeBtn->isEnabled());
    QVERIFY(!cancelBtn->isVisibleTo(&w));

    // 1. Trigger Probe -> immediate non-blocking busy state.
    probeBtn->click();
    QVERIFY(!probeBtn->isEnabled());
    QVERIFY(cancelBtn->isVisibleTo(&w));
    QCOMPARE(badge->text(), QStringLiteral("Probing..."));
    QCOMPARE(mock.pendingAsyncCount(), 1);
    QCOMPARE(mock.recordedRequests().last().program, QStringLiteral("lxc"));

    // 2. Cancel restores idle state.
    cancelBtn->click();
    QCOMPARE(mock.pendingAsyncCount(), 0);
    QVERIFY(probeBtn->isEnabled());
    QVERIFY(!cancelBtn->isVisibleTo(&w));
    QCOMPARE(badge->text(), QStringLiteral("Canceled"));

    // 3. Completion updates badge and re-enables Probe.
    probeBtn->click();
    QCOMPARE(mock.pendingAsyncCount(), 1);
    ProcessResult lxcOk;
    lxcOk.started = true;
    lxcOk.exitCode = 0;
    lxcOk.exitStatus = QProcess::NormalExit;
    lxcOk.stdoutBytes = QByteArrayLiteral("5.21 LTS\n");
    QVERIFY(mock.completeNextAsync(lxcOk));
    QCOMPARE(mock.pendingAsyncCount(), 0);
    QVERIFY(probeBtn->isEnabled());
    QVERIFY(!cancelBtn->isVisibleTo(&w));
    QCOMPARE(badge->text(), QStringLiteral("Ready (lxc)"));

    // 4. Destroy while in flight -> cancels cleanly with zero UAF.
    {
      auto transient = std::make_unique<gridlock::ui::LxdLxcTargetSettingsWidget>();
      transient->setWorkspaceRoot(wsDir.path());
      transient->setWorkspaceTrusted(true);
      transient->setProcessRunner(&mock);
      auto* tProbe = transient->findChild<QPushButton*>(QStringLiteral("lxdTargetProbeBtn"));
      QVERIFY(tProbe != nullptr);
      tProbe->click();
      QCOMPARE(mock.pendingAsyncCount(), 1);
    }
    QCOMPARE(mock.pendingAsyncCount(), 0);
  }

  void testAllRunDebugDialogInteractiveControlsHaveAccessibleNames() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());
    auto& cm = gridlock::core::ConfigManager::instance();
    cm.setConfigDirectoryOverride(cfgDir.path());
    cm.setWorkspace(wsDir.path());

    gridlock::ui::LaunchConfigDialog dlg(wsDir.path());
    dlg.addConfigurationFromTemplate(QStringLiteral("hybrid_mpi_openmp"));
    dlg.addConfigurationFromTemplate(QStringLiteral("pthreads_app"));

    QStringList missing;
    auto checkInteractive = [&](QWidget* w) {
      if (!w) return;
      const QString obj = w->objectName();
      if (obj.isEmpty() || obj.startsWith(QStringLiteral("qt_"))) return;
      if (qobject_cast<QDialogButtonBox*>(w->parentWidget()) != nullptr) return;
      if (w->accessibleName().trimmed().isEmpty()) {
        missing.append(QStringLiteral("%1 (%2)").arg(obj, QString::fromLatin1(w->metaObject()->className())));
      }
    };

    for (auto* w : dlg.findChildren<QLineEdit*>()) checkInteractive(w);
    for (auto* w : dlg.findChildren<QComboBox*>()) checkInteractive(w);
    for (auto* w : dlg.findChildren<QSpinBox*>()) checkInteractive(w);
    for (auto* w : dlg.findChildren<QCheckBox*>()) checkInteractive(w);
    for (auto* w : dlg.findChildren<QPushButton*>()) checkInteractive(w);
    for (auto* w : dlg.findChildren<QToolButton*>()) checkInteractive(w);
    for (auto* w : dlg.findChildren<QTableWidget*>()) checkInteractive(w);

    missing.sort();
    QVERIFY2(missing.isEmpty(),
             qPrintable(QStringLiteral("%1 interactive widget(s) missing accessibleName():\n  %2")
                            .arg(missing.size())
                            .arg(missing.join(QStringLiteral("\n  ")))));
  }
};

QTEST_MAIN(TestLaunchConfigAsyncProbesAndA11y)
#include "test_launch_config_async_probes_and_a11y.moc"
