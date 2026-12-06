/**
 * @file test_ui_launch_configs.cpp
 * @brief Headless QTest coverage for LaunchConfigDialog, env var editor, and Run without Debugger (Ctrl+F5).
 */

#include "test_ui.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTemporaryDir>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/LaunchConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "ui/dialogs/project/LaunchConfigDialog.hpp"
#include "ui/dialogs/project/ProjectSettingsDialog.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/mainwindow/MainWindow.hpp"

void TestMainWindowUI::testLaunchConfigDialogEnvEditorAndRunWithoutDebugger() {
  QTemporaryDir wsDir;
  QVERIFY(wsDir.isValid());
  const QString srcPath = wsDir.filePath(QStringLiteral("env_echo.cpp"));
  const QString binPath = wsDir.filePath(QStringLiteral("env_echo"));
  {
    QFile f(srcPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write(
        "#include <cstdlib>\n"
        "#include <cstdio>\n"
        "int main(int argc, char** argv) {\n"
        "  const char* v = std::getenv(\"GRIDLOCK_RUN_TAG\");\n"
        "  std::printf(\"TAG=%s ARGC=%d\\n\", v ? v : \"NONE\", argc);\n"
        "  return 0;\n"
        "}\n");
  }

  auto& cfg = gridlock::core::ConfigManager::instance();
  const QString origWs = cfg.workspacePath();
  cfg.setWorkspace(wsDir.path());

  auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
  mw.show();
  QApplication::processEvents();
  QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));
  QApplication::processEvents();

  // 1. ProjectSettingsDialog exposes Environment Variables editor and persists KEY=VALUE pairs.
  {
    gridlock::ui::ProjectSettingsDialog psDlg(&mw);
    auto* envTable = psDlg.findChild<QTableWidget*>(QStringLiteral("envVarsTable"));
    auto* addEnvBtn = psDlg.findChild<QPushButton*>(QStringLiteral("envVarsAddBtn"));
    QVERIFY(envTable != nullptr && addEnvBtn != nullptr);
    addEnvBtn->click();
    const int r = envTable->rowCount() - 1;
    QVERIFY(r >= 0);
    envTable->item(r, 0)->setText(QStringLiteral("PS_TEST_VAR"));
    envTable->item(r, 1)->setText(QStringLiteral("alpha=1"));
    psDlg.accept();
  }
  QVERIFY(QString::fromStdString(cfg.loadProjectSettings().environmentVariables)
              .contains(QStringLiteral("PS_TEST_VAR=alpha=1")));

  // 2. LaunchConfigDialog creates/edits named configs with env vars and syncs #toolbarLaunchConfigSelector.
  {
    gridlock::ui::LaunchConfigDialog lcDlg(wsDir.path(), &mw);
    auto* addCfgBtn = lcDlg.findChild<QPushButton*>(QStringLiteral("launchConfigAddBtn"));
    auto* nameEdit = lcDlg.findChild<QLineEdit*>(QStringLiteral("launchConfigNameEdit"));
    auto* targetCombo = lcDlg.findChild<QComboBox*>(QStringLiteral("launchConfigTargetCombo"));
    auto* argsEdit = lcDlg.findChild<QLineEdit*>(QStringLiteral("launchConfigArgsEdit"));
    auto* ranksSpin = lcDlg.findChild<QSpinBox*>(QStringLiteral("launchConfigRanksSpin"));
    auto* envTable = lcDlg.findChild<QTableWidget*>(QStringLiteral("envVarsTable"));
    auto* addEnvBtn = lcDlg.findChild<QPushButton*>(QStringLiteral("envVarsAddBtn"));
    QVERIFY(addCfgBtn && nameEdit && targetCombo && argsEdit && ranksSpin && envTable && addEnvBtn);

    addCfgBtn->click();
    nameEdit->setText(QStringLiteral("Direct Env Run"));
    targetCombo->setCurrentText(srcPath);
    argsEdit->setText(QStringLiteral("--fast --step"));
    ranksSpin->setValue(1);
    addEnvBtn->click();
    const int r = envTable->rowCount() - 1;
    envTable->item(r, 0)->setText(QStringLiteral("GRIDLOCK_RUN_TAG"));
    envTable->item(r, 1)->setText(QStringLiteral("HYDROGEN_42"));
    lcDlg.accept();
  }

  mw.refreshLaunchConfigSelector();
  auto* lcSelector = mw.findChild<QComboBox*>(QStringLiteral("toolbarLaunchConfigSelector"));
  QVERIFY(lcSelector != nullptr);
  const int directIdx = lcSelector->findText(QStringLiteral("Direct Env Run"));
  QVERIFY(directIdx >= 0);
  lcSelector->setCurrentIndex(directIdx);
  QApplication::processEvents();
  QCOMPARE(cfg.loadProjectSettings().mpiRanks, 1);
  QCOMPARE(cfg.loadProjectSettings().targetArguments, QStringLiteral("--fast --step"));

  // 3. Verify shortcut & Command Palette registration for Run without Debugger (Ctrl+F5).
  QCOMPARE(gridlock::core::ShortcutManager::instance().shortcutForAction(
               QStringLiteral("debug.run_without_debugger")),
           QKeySequence(Qt::CTRL | Qt::Key_F5));
  {
    gridlock::ui::CommandPaletteDialog cp(&mw);
    cp.populateFromMainWindow(&mw);
    cp.openWithPrefix(QStringLiteral(">Run without Debugger"));
    QVERIFY(cp.resultCount() > 0);
    cp.close();
  }

  // 4. Trigger Run without Debugger: compiles if needed, runs QProcess without GDB/DAP, streams stdout.
  QVERIFY(mw.ensureTargetBinaryCompiled());
  QVERIFY(QFileInfo::exists(binPath));
  QVERIFY(mw.runTargetWithoutDebuggerWorkflow());
  QVERIFY(!mw.isDebugSessionActive());

  auto* outputView = mw.findChild<QPlainTextEdit*>(QStringLiteral("programOutputView"));
  QVERIFY(outputView != nullptr);
  QTRY_VERIFY_WITH_TIMEOUT(
      outputView->toPlainText().contains(QStringLiteral("TAG=HYDROGEN_42")), 15000);
  QTRY_VERIFY_WITH_TIMEOUT(!mw.isNonDebugRunActive(), 10000);

  mw.hide();
  cfg.setWorkspace(origWs);
}
