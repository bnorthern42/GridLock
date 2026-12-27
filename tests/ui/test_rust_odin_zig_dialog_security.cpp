/**
 * @file test_rust_odin_zig_dialog_security.cpp
 * @brief Red-Green TDD headless UI tests for RustOdinZigDialog zero-click ACE prevention,
 *        Odin settings preservation, and BuildDiagnosticsDockWidget PATH ordering & step queues.
 */

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QObject>
#include <QPixmap>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/project/BuildProfileManager.hpp"
#include "core/project/ToolchainProjectDetector.hpp"
#include "core/project/ExternalToolchainTypes.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"

using gridlock::core::BuildCommandSpec;
using gridlock::core::ConfigManager;
using gridlock::core::LaunchConfigManager;
using gridlock::core::ToolchainProjectDetector;
using gridlock::core::ToolchainWorkspaceSettings;
using gridlock::ui::BuildDiagnosticsDockWidget;
using gridlock::ui::LaunchConfigDialog;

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

class TestRustOdinZigDialogSecurity : public QObject {
  Q_OBJECT

 private slots:
  void testDialogOpenUntrustedDoesNotExecuteZigOrOdinSentinel();
  void testDialogSavePreservesOdinPathAndExtraArgs();
  void testUnifiedTemplatePickerBeforeLaunchAndUntrustedGating();
  void testBuildDockAppendsFallbackPathAfterUserPath();
  void testBuildDockSequentialQueueAbortsOnFailureAndNamesMissingExe();
  void testRustStandaloneCleanDoesNotCompileAndStatusLabelsMatch();
};

void TestRustOdinZigDialogSecurity::testDialogOpenUntrustedDoesNotExecuteZigOrOdinSentinel() {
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

  LaunchConfigDialog dlg(ws, nullptr, QStringLiteral("zig"), ws);
  QApplication::processEvents();
  QVERIFY2(!QFileInfo::exists(zigMarker),
           "Opening LaunchConfigDialog on untrusted workspace executed workspace zig_path!");
  QVERIFY2(!QFileInfo::exists(odinMarker),
           "Opening LaunchConfigDialog on untrusted workspace executed workspace odin_path!");
}

void TestRustOdinZigDialogSecurity::testDialogSavePreservesOdinPathAndExtraArgs() {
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

  LaunchConfigDialog dlg(ws, nullptr, QStringLiteral("odin"), ws);
  auto* applyBtn = dlg.findChild<QPushButton*>(QStringLiteral("launchConfigApplyBtn"));
  QVERIFY(applyBtn != nullptr);
  applyBtn->click();
  QApplication::processEvents();

  const auto reloaded = ToolchainProjectDetector::loadWorkspaceSettings(ws);
  QCOMPARE(reloaded.odinPath, QStringLiteral("/opt/odin/odin"));
  QCOMPARE(reloaded.odinExtraArgs, QStringLiteral("-microarch:native -define:FOO=1"));
}

void TestRustOdinZigDialogSecurity::testUnifiedTemplatePickerBeforeLaunchAndUntrustedGating() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir wsTmp;
  QVERIFY(wsTmp.isValid());

  const QString ws = wsTmp.path();
  writeFile(ws + QStringLiteral("/Makefile"), ".PHONY: all clean\nall:\n\t@true\nclean:\n\t@true\n");
  writeFile(ws + QStringLiteral("/ols.json"), "{\"collections\":[{\"name\":\"core_ext\",\"path\":\"libs/ext\"}]}\n");
  writeFile(ws + QStringLiteral("/Cargo.toml"), "[package]\nname = \"solver_rs\"\nversion = \"0.1.0\"\n");

  LaunchConfigDialog dlg(ws, nullptr, QStringLiteral("odin"), ws);
  QMenu* tmplMenu = dlg.templatePickerMenu();
  QVERIFY(tmplMenu != nullptr);
  QVERIFY(tmplMenu->findChild<QLineEdit*>(QStringLiteral("launchConfigTemplateSearchEdit")) != nullptr);
  QVERIFY(tmplMenu->findChild<QAction*>(QStringLiteral("actionAddTemplate_odin")) != nullptr);
  QVERIFY(tmplMenu->findChild<QAction*>(QStringLiteral("actionAddTemplate_cargo")) != nullptr);
  QVERIFY(tmplMenu->findChild<QAction*>(QStringLiteral("actionAddTemplate_zig")) != nullptr);
  QVERIFY(tmplMenu->findChild<QAction*>(QStringLiteral("actionAddTemplate_make_autotools")) != nullptr);
  QVERIFY(tmplMenu->findChild<QAction*>(QStringLiteral("actionAddTemplate_native_cpp")) != nullptr);

  // Untrusted workspace blocks Odin and Make build buttons while keeping static manifests readable.
  auto* banner = dlg.findChild<QFrame*>(QStringLiteral("launchConfigTrustBanner"));
  auto* odinBuildBtn = dlg.findChild<QPushButton*>(QStringLiteral("odinBuildBtn"));
  auto* odinCols = dlg.findChild<QTableWidget*>(QStringLiteral("odinCollectionsTable"));
  QVERIFY(banner && odinBuildBtn && odinCols);
  QVERIFY(!banner->isHidden());
  QVERIFY(!odinBuildBtn->isEnabled());
  QCOMPARE(odinCols->rowCount(), 1);

  // Before Launch steps: add Configure step and move it above Build, then persist & verify round-trip.
  auto* stepsTable = dlg.findChild<QTableWidget*>(QStringLiteral("beforeLaunchStepsTable"));
  auto* stepKindCombo = dlg.findChild<QComboBox*>(QStringLiteral("beforeLaunchStepKindCombo"));
  auto* stepAddBtn = dlg.findChild<QPushButton*>(QStringLiteral("beforeLaunchAddBtn"));
  auto* stepUpBtn = dlg.findChild<QPushButton*>(QStringLiteral("beforeLaunchMoveUpBtn"));
  QVERIFY(stepsTable && stepKindCombo && stepAddBtn && stepUpBtn);
  QCOMPARE(stepsTable->rowCount(), 1);
  stepKindCombo->setCurrentIndex(stepKindCombo->findData(QStringLiteral("configure")));
  stepAddBtn->click();
  QCOMPARE(stepsTable->rowCount(), 2);
  stepUpBtn->click();
  QCOMPARE(stepsTable->item(0, 1)->text(), QStringLiteral("Configure"));
  QCOMPARE(stepsTable->item(1, 1)->text(), QStringLiteral("Build"));

  // Switch to Make/Autotools template -> static Makefile targets visible, build/introspect blocked when untrusted.
  dlg.addConfigurationFromTemplate(QStringLiteral("make_autotools"));
  auto* makeIntroBtn = dlg.findChild<QPushButton*>(QStringLiteral("makeAutotoolsIntrospectBtn"));
  auto* makeBuildBtn = dlg.findChild<QPushButton*>(QStringLiteral("makeAutotoolsBuildBtn"));
  auto* makeTable = dlg.findChild<QTableWidget*>(QStringLiteral("makeAutotoolsTargetTable"));
  QVERIFY(makeIntroBtn && makeBuildBtn && makeTable);
  QVERIFY(!makeIntroBtn->isEnabled());
  QVERIFY(!makeBuildBtn->isEnabled());
  QCOMPARE(makeTable->rowCount(), 2);

  // Optional offscreen screenshot capture for documentation & visual verification.
  const QString shotDir = QString::fromUtf8(qgetenv("GRIDLOCK_SAVE_LAUNCH_HUB_SCREENSHOTS")).trimmed();
  if (!shotDir.isEmpty()) {
    QDir().mkpath(shotDir);
    dlg.addConfigurationFromTemplate(QStringLiteral("cargo"));
    dlg.resize(1120, 740);
    auto capturePair = [&](const QString& tag, const QString& provider) {
      dlg.selectOrCreateProviderConfig(provider);
      gridlock::core::ThemeManager::instance().applyTheme(QStringLiteral("nord_dark"), false);
      dlg.show();
      QApplication::processEvents();
      QVERIFY(dlg.grab().save(QDir(shotDir).filePath(QStringLiteral("%1-dark.png").arg(tag))));
      gridlock::core::ThemeManager::instance().applyTheme(QStringLiteral("github_light"), false);
      QApplication::processEvents();
      QVERIFY(dlg.grab().save(QDir(shotDir).filePath(QStringLiteral("%1-light.png").arg(tag))));
    };
    capturePair(QStringLiteral("run_debug_configs_native"), QStringLiteral("native"));
    capturePair(QStringLiteral("run_debug_configs_odin"), QStringLiteral("odin"));
    capturePair(QStringLiteral("run_debug_configs_make"), QStringLiteral("make"));
    capturePair(QStringLiteral("run_debug_configs_cargo"), QStringLiteral("cargo"));
    dlg.hide();
  }

  dlg.accept();
  const auto saved = LaunchConfigManager::instance().loadForWorkspace(ws);
  bool verifiedOdinSteps = false;
  for (const auto& c : saved) {
    if (c.providerId == QLatin1String("odin")) {
      QCOMPARE(c.beforeLaunchSteps.size(), 2);
      QCOMPARE(c.beforeLaunchSteps.at(0).kind, QStringLiteral("configure"));
      QCOMPARE(c.beforeLaunchSteps.at(1).kind, QStringLiteral("build"));
      verifiedOdinSteps = true;
    }
  }
  QVERIFY(verifiedOdinSteps);
}

void TestRustOdinZigDialogSecurity::testBuildDockAppendsFallbackPathAfterUserPath() {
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

void TestRustOdinZigDialogSecurity::testBuildDockSequentialQueueAbortsOnFailureAndNamesMissingExe() {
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

void TestRustOdinZigDialogSecurity::testRustStandaloneCleanDoesNotCompileAndStatusLabelsMatch() {
  IsolatedConfigGuard cfg;
  QVERIFY(cfg.cfgTmp.isValid());
  QTemporaryDir wsTmp;
  QVERIFY(wsTmp.isValid());

  const QString ws = wsTmp.path();
  const QString src = ws + QStringLiteral("/solo.rs");
  writeFile(src, "fn main() {}\n");
  ConfigManager::instance().trustWorkspace(ws);

  LaunchConfigDialog dlg(ws, nullptr, QStringLiteral("cargo"), src);
  QSignalSpy runSpy(&dlg, &LaunchConfigDialog::runBuildCommandRequested);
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

QTEST_MAIN(TestRustOdinZigDialogSecurity)
#include "test_rust_odin_zig_dialog_security.moc"
