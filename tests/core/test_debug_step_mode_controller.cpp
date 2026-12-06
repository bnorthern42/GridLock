/**
 * @file test_debug_step_mode_controller.cpp
 * @brief Unit tests for Auto-Assembly Step Mode on sourceless frames.
 */

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include "../../src/core/hpc/DebugStepModeController.hpp"

using gridlock::core::DebugStepModeController;
using gridlock::core::utils::SourceSubstitution;

class TestDebugStepModeController : public QObject {
  Q_OBJECT

 private slots:
  void testEmptyAndMissingFullnameEnablesAssemblyStepMode() {
    DebugStepModeController ctrl;
    QVERIFY(!ctrl.isAssemblyStepMode());
    QCOMPARE(ctrl.miCommandFor(DebugStepModeController::StepAction::StepInto),
             QStringLiteral("-exec-step"));
    QCOMPARE(ctrl.miCommandFor(DebugStepModeController::StepAction::StepOver),
             QStringLiteral("-exec-next"));

    // Empty fullname -> assembly step mode ON.
    QVERIFY(ctrl.updateForStoppedFrame(QString(), 0, {}));
    QVERIFY(ctrl.isAssemblyStepMode());
    QCOMPARE(ctrl.miCommandFor(DebugStepModeController::StepAction::StepInto),
             QStringLiteral("-exec-step-instruction"));
    QCOMPARE(ctrl.miCommandFor(DebugStepModeController::StepAction::StepOver),
             QStringLiteral("-exec-next-instruction"));

    // Non-existent file on disk -> stays in assembly step mode.
    QVERIFY(ctrl.updateForStoppedFrame(QStringLiteral("/nonexistent/libmfem/solvers.cpp"), 42, {}));
    QVERIFY(ctrl.isAssemblyStepMode());
    QCOMPARE(ctrl.miCommandFor(DebugStepModeController::StepAction::StepInto),
             QStringLiteral("-exec-step-instruction"));
    QCOMPARE(ctrl.miCommandFor(DebugStepModeController::StepAction::StepOver),
             QStringLiteral("-exec-next-instruction"));
  }

  void testValidOrRemappedFullnameRestoresSourceStepMode() {
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString localFile = QDir(tmpDir.path()).filePath(QStringLiteral("solvers.cpp"));
    QFile f(localFile);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("int main() { return 0; }\n");
    f.close();

    DebugStepModeController ctrl;
    QVERIFY(ctrl.updateForStoppedFrame(QString(), 0, {}));
    QVERIFY(ctrl.isAssemblyStepMode());

    // Direct existing file restores source stepping.
    QVERIFY(!ctrl.updateForStoppedFrame(localFile, 1, {}));
    QVERIFY(!ctrl.isAssemblyStepMode());
    QCOMPARE(ctrl.miCommandFor(DebugStepModeController::StepAction::StepInto),
             QStringLiteral("-exec-step"));
    QCOMPARE(ctrl.miCommandFor(DebugStepModeController::StepAction::StepOver),
             QStringLiteral("-exec-next"));

    // Re-enter sourceless frame, then resolve via source-path remapping.
    QVERIFY(ctrl.updateForStoppedFrame(QStringLiteral("/tmp/spack-stage/mfem-4.9/solvers.cpp"), 1, {}));
    QVERIFY(ctrl.isAssemblyStepMode());

    const std::vector<SourceSubstitution> rules = {
        {QStringLiteral("/tmp/spack-stage/mfem-4.9"), tmpDir.path()},
    };
    QVERIFY(!ctrl.updateForStoppedFrame(QStringLiteral("/tmp/spack-stage/mfem-4.9/solvers.cpp"), 1, rules));
    QVERIFY(!ctrl.isAssemblyStepMode());
    QCOMPARE(ctrl.resolvedSourcePath(), localFile);
    QCOMPARE(ctrl.miCommandFor(DebugStepModeController::StepAction::StepInto),
             QStringLiteral("-exec-step"));
    QCOMPARE(ctrl.miCommandFor(DebugStepModeController::StepAction::StepOver),
             QStringLiteral("-exec-next"));
  }
};

int run_debug_step_mode_controller(int argc, char** argv) {
  TestDebugStepModeController tc;
  return QTest::qExec(&tc, argc, argv);
}
#include "test_debug_step_mode_controller.moc"
