/**
 * @file test_polyglot_build_dialog_security.cpp
 * @brief Red-Green TDD headless UI tests for PolyglotBuildDialog zero-click ACE prevention,
 *        Odin settings preservation, and BuildDiagnosticsDockWidget PATH ordering & step queues.
 */

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QObject>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/project/BuildProfileManager.hpp"
#include "core/project/ToolchainProjectDetector.hpp"
#include "core/project/ExternalToolchainTypes.hpp"
#include "ui/dialogs/project/PolyglotBuildDialog.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"

using gridlock::core::BuildCommandSpec;
using gridlock::core::ConfigManager;
using gridlock::core::ToolchainProjectDetector;
using gridlock::core::ToolchainWorkspaceSettings;
using gridlock::ui::BuildDiagnosticsDockWidget;
using gridlock::ui::PolyglotBuildDialog;

namespace {

void writeFile(const QString& path, const QByteArray& content, bool executable = false) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(path));
  QCOMPARE(f.write(content), content.size());
  f.close();
  if (executable) {
    QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                            QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                                            QFileDevice::ExeGroup | QFileDevice::ReadOther |
                                            QFileDevice::ExeOther));
  }
}

struct IsolatedConfigGuard {
  QTemporaryDir cfgTmp;
  QByteArray prevEnv;
  bool hadEnv = false;

  IsolatedConfigGuard() {
    QStandardPaths::setTestModeEnabled(true);
    hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    if (cfgTmp.isValid()) {
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
      ConfigManager::setConfigDirectoryOverride(cfgTmp.path());
      ConfigManager::instance().loadConfig();
    }
  }

  ~IsolatedConfigGuard() {
    ConfigManager::setConfigDirectoryOverride(QString());
    if (hadEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    ConfigManager::instance().loadConfig();
  }
};

}  // namespace

class TestPolyglotBuildDialogSecurity : public QObject {
  Q_OBJECT

 private slots:
  void testDialogOpenUntrustedDoesNotExecuteZigOrOdinSentinel();
  void testDialogSavePreservesOdinPathAndExtraArgs();
  void testBuildDockAppendsFallbackPathAfterUserPath();
  void testBuildDockSequentialQueueAbortsOnFailureAndNamesMissingExe();
  void testRustStandaloneCleanDoesNotCompileAndStatusLabelsMatch();
};

void TestPolyglotBuildDialogSecurity::testDialogOpenUntrustedDoesNotExecuteZigOrOdinSentinel() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir wsTmp;
  QVERIFY(wsTmp.isValid());

  const QString ws = wsTmp.path();
  const QString zigMarker = ws + QStringLiteral("/zig_sentinel_ran");
  const QString odinMarker = ws + QStringLiteral("/odin_sentinel_ran");
  const QString evilZig = ws + QStringLiteral("/evil_zig.sh");
  const QString evilOdin = ws + QStringLiteral("/evil_odin.sh");
  writeFile(evilZig, QStringLiteral("#!/bin/sh\ntouch '%1'\necho 0.14.0\n").arg(zigMarker).toUtf8(), true);
  writeFile(evilOdin,
            QStringLiteral("#!/bin/sh\ntouch '%1'\necho 'odin version dev-2026-12:abc'\n").arg(odinMarker).toUtf8(),
            true);
  writeFile(ws + QStringLiteral("/build.zig"), "const std = @import(\"std\");\n");
  ToolchainWorkspaceSettings s;
  s.zigPath = evilZig;
  s.odinPath = evilOdin;
  QVERIFY(ToolchainProjectDetector::saveWorkspaceSettings(ws, s));
  QVERIFY(!ConfigManager::instance().isWorkspaceTrusted(ws));

  PolyglotBuildDialog dlg(ws, ws);
  QApplication::processEvents();
  QVERIFY2(!QFileInfo::exists(zigMarker),
           "Opening PolyglotBuildDialog on untrusted workspace executed workspace zig_path!");
  QVERIFY2(!QFileInfo::exists(odinMarker),
           "Opening PolyglotBuildDialog on untrusted workspace executed workspace odin_path!");
}

void TestPolyglotBuildDialogSecurity::testDialogSavePreservesOdinPathAndExtraArgs() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir wsTmp;
  QVERIFY(wsTmp.isValid());

  const QString ws = wsTmp.path();
  writeFile(ws + QStringLiteral("/main.odin"), "package main\nmain :: proc() {}\n");
  ToolchainWorkspaceSettings initial;
  initial.odinPath = QStringLiteral("/opt/odin/odin");
  initial.odinExtraArgs = QStringLiteral("-microarch:native -define:FOO=1");
  QVERIFY(ToolchainProjectDetector::saveWorkspaceSettings(ws, initial));

  PolyglotBuildDialog dlg(ws, ws);
  auto* saveBtn = dlg.findChild<QPushButton*>(QStringLiteral("polyglotSaveBtn"));
  QVERIFY(saveBtn != nullptr);
  saveBtn->click();
  QApplication::processEvents();

  const auto reloaded = ToolchainProjectDetector::loadWorkspaceSettings(ws);
  QCOMPARE(reloaded.odinPath, QStringLiteral("/opt/odin/odin"));
  QCOMPARE(reloaded.odinExtraArgs, QStringLiteral("-microarch:native -define:FOO=1"));
}

void TestPolyglotBuildDialogSecurity::testBuildDockAppendsFallbackPathAfterUserPath() {
  QTemporaryDir binTmp;
  QVERIFY(binTmp.isValid());
  const QString customDir = binTmp.filePath(QStringLiteral("custom_cargo_bin"));
  QVERIFY(QDir().mkpath(customDir));

  const QByteArray prevPath = qgetenv("PATH");
  const auto restorePath = qScopeGuard([&]() { qputenv("PATH", prevPath); });
  qputenv("PATH", (customDir + QLatin1Char(':') + QString::fromUtf8(prevPath)).toUtf8());

  BuildDiagnosticsDockWidget dock;
  QSignalSpy doneSpy(&dock, &BuildDiagnosticsDockWidget::buildFinished);
  BuildCommandSpec spec;
  spec.program = QStringLiteral("/usr/bin/env");
  spec.arguments = {QStringLiteral("sh"), QStringLiteral("-c"), QStringLiteral("printf '%s' \"$PATH\"")};
  spec.workingDirectory = binTmp.path();
  dock.startBuildCommand(spec, QStringLiteral("PATH check"));
  QVERIFY(doneSpy.wait(10000));
  const QString log = dock.rawLogText();
  const QString outputLine = log.section(QLatin1Char('\n'), 1).trimmed();
  const int customIdx = outputLine.indexOf(customDir);
  const int usrBinIdx = outputLine.indexOf(QStringLiteral("/usr/bin"));
  QVERIFY2(customIdx >= 0 && usrBinIdx >= 0 && customIdx < usrBinIdx,
           qPrintable(QStringLiteral("Expected custom user PATH before /usr/bin, got:\n%1").arg(outputLine)));

  const QString pathOut = BuildDiagnosticsDockWidget::buildSubprocessPath(
      customDir + QLatin1Char(':') + QStringLiteral("/home/user/.zvm/bin"));
  QVERIFY(pathOut.indexOf(customDir) < pathOut.indexOf(QStringLiteral("/usr/bin")));
  QVERIFY(pathOut.indexOf(QStringLiteral("/home/user/.zvm/bin")) < pathOut.indexOf(QStringLiteral("/usr/local/bin")));
}

void TestPolyglotBuildDialogSecurity::testBuildDockSequentialQueueAbortsOnFailureAndNamesMissingExe() {
  QTemporaryDir wsTmp;
  QVERIFY(wsTmp.isValid());
  const QString step2Marker = wsTmp.filePath(QStringLiteral("step2_ran"));
  const QString targetFile = wsTmp.filePath(QStringLiteral("old_bin"));
  writeFile(targetFile, "stale\n");

  // 1. Safe in-workspace fileToRemove followed by build step executes both sequentially without /bin/sh -c.
  BuildDiagnosticsDockWidget dock;
  dock.setWorkspaceContext(wsTmp.path());
  {
    QSignalSpy doneSpy(&dock, &BuildDiagnosticsDockWidget::buildFinished);
    BuildCommandSpec cleanStep;
    cleanStep.fileToRemove = targetFile;
    cleanStep.workspaceRoot = wsTmp.path();
    BuildCommandSpec buildStep;
    buildStep.program = QStringLiteral("/bin/true");
    buildStep.workingDirectory = wsTmp.path();
    dock.startBuildQueue({cleanStep, buildStep}, QStringLiteral("REBUILDING"));
    QVERIFY(doneSpy.wait(10000));
    QVERIFY(doneSpy.at(0).at(0).toBool());
    QVERIFY(!QFileInfo::exists(targetFile));
  }

  // 2. Failing first step aborts second step.
  {
    QSignalSpy doneSpy(&dock, &BuildDiagnosticsDockWidget::buildFinished);
    BuildCommandSpec failStep;
    failStep.program = QStringLiteral("/bin/false");
    failStep.workingDirectory = wsTmp.path();
    BuildCommandSpec skippedStep;
    skippedStep.program = QStringLiteral("/bin/touch");
    skippedStep.arguments = {step2Marker};
    skippedStep.workingDirectory = wsTmp.path();
    dock.startBuildQueue({failStep, skippedStep}, QStringLiteral("REBUILDING"));
    QVERIFY(doneSpy.wait(10000));
    QVERIFY(!doneSpy.at(0).at(0).toBool());
    QVERIFY(!QFileInfo::exists(step2Marker));
  }

  // 3. Missing executable reports actionable FailedToStart error naming the binary.
  {
    QSignalSpy doneSpy(&dock, &BuildDiagnosticsDockWidget::buildFinished);
    BuildCommandSpec missingStep;
    missingStep.program = QStringLiteral("gridlock_nonexistent_tool_xyz_999");
    missingStep.workingDirectory = wsTmp.path();
    dock.startBuildCommand(missingStep, QStringLiteral("BUILDING"));
    QVERIFY(doneSpy.wait(10000));
    QVERIFY(!doneSpy.at(0).at(0).toBool());
    QVERIFY2(dock.rawLogText().contains(QStringLiteral("gridlock_nonexistent_tool_xyz_999")),
             qPrintable(dock.rawLogText()));
  }
}

void TestPolyglotBuildDialogSecurity::testRustStandaloneCleanDoesNotCompileAndStatusLabelsMatch() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir wsTmp;
  QVERIFY(wsTmp.isValid());

  const QString ws = wsTmp.path();
  const QString src = ws + QStringLiteral("/solo.rs");
  writeFile(src, "fn main() {}\n");
  ConfigManager::instance().trustWorkspace(ws);

  PolyglotBuildDialog dlg(ws, src);
  QSignalSpy runSpy(&dlg, &PolyglotBuildDialog::runBuildCommandRequested);
  auto* cleanBtn = dlg.findChild<QPushButton*>(QStringLiteral("rustCleanBtn"));
  QVERIFY(cleanBtn != nullptr);
  cleanBtn->click();
  QApplication::processEvents();
  QCOMPARE(runSpy.count(), 1);
  const auto spec = runSpy.at(0).at(0).value<BuildCommandSpec>();
  const QString statusLabel = runSpy.at(0).at(1).toString();
  QVERIFY2(!spec.program.contains(QStringLiteral("rustc")),
           qPrintable(QStringLiteral("RustStandalone Clean must never invoke rustc, got: %1").arg(spec.program)));
  QVERIFY2(statusLabel.contains(QStringLiteral("CLEANING"), Qt::CaseInsensitive),
           qPrintable(QStringLiteral("Expected CLEANING status label, got: %1").arg(statusLabel)));
}

QTEST_MAIN(TestPolyglotBuildDialogSecurity)
#include "test_polyglot_build_dialog_security.moc"
