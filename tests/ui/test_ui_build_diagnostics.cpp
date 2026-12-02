/**
 * @file test_ui_build_diagnostics.cpp
 * @brief Headless QTest coverage for BuildDiagnosticsDockWidget, build profiles, jump-to-source, and editor squiggles.
 */

#include "test_ui.hpp"

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolBar>
#include <QToolButton>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"

void TestMainWindowUI::testBuildDiagnosticsDockJumpAndSquiggles() {
  QTemporaryDir wsDir;
  QVERIFY(wsDir.isValid());
  const QString srcPath = wsDir.filePath(QStringLiteral("broken_diag.cpp"));
  {
    QFile f(srcPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write(
        "#include <cstdio>\n"
        "int main() {\n"
        "  int unused_var = 42;\n"
        "  std::printf(\"hi\")\n"
        "  return 0;\n"
        "}\n");
  }

  auto& mw = gridlock::tests::acquireSharedMainWindow(1280, 800);
  mw.show();
  QApplication::processEvents();

  QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));
  mw.loadSourceFile(srcPath);
  QApplication::processEvents();

  auto* buildDock = mw.findChild<gridlock::ui::BuildDiagnosticsDockWidget*>(QStringLiteral("BuildDiagnosticsDock"));
  QVERIFY(buildDock);
  auto* profileCombo = buildDock->findChild<QComboBox*>(QStringLiteral("buildProfileCombo"));
  auto* buildBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockBuildBtn"));
  auto* rebuildBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockRebuildBtn"));
  auto* reconfBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockReconfigureBtn"));
  auto* cleanBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockCleanBtn"));
  auto* cancelBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockCancelBtn"));
  auto* errFilterBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildFilterErrorsBtn"));
  auto* warnFilterBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildFilterWarningsBtn"));
  auto* allFilterBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildFilterAllBtn"));
  auto* textFilterEdit = buildDock->findChild<QLineEdit*>(QStringLiteral("buildFilterEdit"));
  auto* diagTable = buildDock->findChild<QTableWidget*>(QStringLiteral("buildDiagnosticsTable"));
  QVERIFY(profileCombo && buildBtn && rebuildBtn && reconfBtn && cleanBtn && cancelBtn &&
          errFilterBtn && warnFilterBtn && allFilterBtn && textFilterEdit && diagTable);

  // Trigger non-blocking build on the broken source file.
  QVERIFY(mw.buildTargetWorkflow());
  QTRY_VERIFY_WITH_TIMEOUT(!buildDock->isBuildRunning() && diagTable->rowCount() > 0, 10000);
  QVERIFY(buildDock->errorCount() >= 1);

  // Open editor view must have received diagnostic squiggles.
  auto* sv = mw.sourceCodeView();
  QVERIFY(sv);
  QVERIFY(!sv->diagnostics().isEmpty());

  // Filtering by Errors / All / text updates visible row count cleanly.
  errFilterBtn->click();
  QApplication::processEvents();
  const int errRows = diagTable->rowCount();
  QVERIFY(errRows >= 1 && errRows == buildDock->errorCount());
  allFilterBtn->click();
  QApplication::processEvents();
  QVERIFY(diagTable->rowCount() >= errRows);

  // Activating a diagnostic row jumps the editor cursor to the diagnostic's line.
  const int targetLine = diagTable->item(0, 2)->text().toInt();
  QVERIFY(targetLine > 0);
  {
    QTextCursor top(sv->document());
    top.movePosition(QTextCursor::Start);
    sv->setTextCursor(top);
  }
  emit diagTable->cellActivated(0, 0);
  QApplication::processEvents();
  QCOMPARE(sv->textCursor().blockNumber() + 1, targetLine);
}

void TestMainWindowUI::testReconfigureBuildDirectoryAndNaturalToolbarSizing() {
  QTemporaryDir cfgDir;
  QTemporaryDir rootTmp;
  QVERIFY(cfgDir.isValid() && rootTmp.isValid());

  const QByteArray prevTestCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWorkspace = gridlock::core::ConfigManager::instance().workspacePath();
  const bool prevTestMode = QStandardPaths::isTestModeEnabled();

  struct EnvRestoreGuard {
    QByteArray testCfg;
    QString workspace;
    bool testMode;
    ~EnvRestoreGuard() {
      if (testCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", testCfg);
      QStandardPaths::setTestModeEnabled(testMode);
      gridlock::core::ConfigManager::instance().setWorkspace(workspace);
      gridlock::core::ThemeManager::instance().applyThemeAndFonts();
    }
  } envGuard{prevTestCfg, prevWorkspace, prevTestMode};

  QStandardPaths::setTestModeEnabled(true);
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
  gridlock::core::ThemeManager::instance().applyThemeAndFonts();

  // 1a. Unconfigured Meson workspace: Tools -> Reconfigure Build Directory reveals BuildOutputDock
  //     and runs initial `meson setup` (without `--reconfigure`), creating meson-private/coredata.dat.
  const QString mesonWs = rootTmp.filePath(QStringLiteral("meson_reconf_ws"));
  QVERIFY(QDir().mkpath(mesonWs));
  {
    QFile mf(QDir(mesonWs).filePath(QStringLiteral("meson.build")));
    QVERIFY(mf.open(QIODevice::WriteOnly | QIODevice::Text));
    mf.write("project('reconf_demo', 'c')\nexecutable('demo_app', 'main.c')\n");
    QFile cf(QDir(mesonWs).filePath(QStringLiteral("main.c")));
    QVERIFY(cf.open(QIODevice::WriteOnly | QIODevice::Text));
    cf.write("int main(void) { return 0; }\n");
  }

  auto& mw = gridlock::tests::acquireSharedMainWindow(1280, 800);
  mw.show();
  QApplication::processEvents();

  auto* buildOutDock = mw.findChild<QDockWidget*>(QStringLiteral("BuildOutputDock"));
  auto* buildDock = mw.findChild<gridlock::ui::BuildDiagnosticsDockWidget*>(QStringLiteral("BuildDiagnosticsDock"));
  auto* reconfAct = mw.findChild<QAction*>(QStringLiteral("actionReconfigureBuildDir"));
  QVERIFY(buildOutDock != nullptr && buildDock != nullptr && reconfAct != nullptr);

  auto* profileCombo = buildDock->findChild<QComboBox*>(QStringLiteral("buildProfileCombo"));
  auto* reconfBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockReconfigureBtn"));
  auto* statusLabel = buildDock->findChild<QLabel*>(QStringLiteral("buildStatusLabel"));
  auto* rawLogView = buildDock->findChild<QPlainTextEdit*>(QStringLiteral("buildRawLogView"));
  auto* diagTable = buildDock->findChild<QTableWidget*>(QStringLiteral("buildDiagnosticsTable"));
  QVERIFY(profileCombo && reconfBtn && statusLabel && rawLogView && diagTable);

  QVERIFY(mw.switchWorkspaceDirectory(mesonWs));
  buildOutDock->hide();
  QApplication::processEvents();
  QVERIFY(!buildOutDock->isVisible());
  QVERIFY(!QFileInfo::exists(QDir(mesonWs).filePath(QStringLiteral("builddir/meson-private/coredata.dat"))));

  reconfAct->trigger();
  QApplication::processEvents();
  QVERIFY2(buildOutDock->isVisible(), "BuildOutputDock must become visible when Reconfigure Build Directory is triggered");
  QTRY_VERIFY_WITH_TIMEOUT(!buildDock->isBuildRunning(), 15000);

  const QString initialMesonLog = rawLogView->toPlainText();
  QVERIFY2(initialMesonLog.contains(QStringLiteral("meson setup")),
           qPrintable(QStringLiteral("Expected initial meson setup in log, got:\n%1").arg(initialMesonLog)));
  QVERIFY2(!initialMesonLog.contains(QStringLiteral("--reconfigure")),
           qPrintable(QStringLiteral("Unconfigured build dir must fall back to configureCommand() without --reconfigure:\n%1")
                          .arg(initialMesonLog)));
  QVERIFY2(QFileInfo::exists(QDir(mesonWs).filePath(QStringLiteral("builddir/meson-private/coredata.dat"))),
           "Initial Meson configure must create builddir/meson-private/coredata.dat");
  QVERIFY2(!statusLabel->text().contains(QStringLiteral("Failed"), Qt::CaseInsensitive),
           qPrintable(QStringLiteral("Unexpected Meson configure failure status: %1").arg(statusLabel->text())));

  // 1b. Already-configured Meson workspace: Reconfigure button runs `meson setup --reconfigure`.
  buildOutDock->hide();
  profileCombo->setCurrentText(QStringLiteral("Release"));
  QApplication::processEvents();
  reconfBtn->click();
  QApplication::processEvents();
  QVERIFY(buildOutDock->isVisible());
  QTRY_VERIFY_WITH_TIMEOUT(!buildDock->isBuildRunning(), 15000);

  const QString secondMesonLog = rawLogView->toPlainText();
  QVERIFY2(secondMesonLog.contains(QStringLiteral("--reconfigure")) &&
               secondMesonLog.contains(QStringLiteral("--buildtype=release")),
           qPrintable(QStringLiteral("Configured Meson build dir must run meson setup --reconfigure --buildtype=release:\n%1")
                          .arg(secondMesonLog)));
  QVERIFY2(!statusLabel->text().contains(QStringLiteral("Failed"), Qt::CaseInsensitive),
           qPrintable(QStringLiteral("Unexpected Meson reconfigure failure status: %1").arg(statusLabel->text())));

  // 1c. CMake workspace: Reconfigure runs `cmake -S ... -B ...` and generates CMakeCache.txt.
  const QString cmakeWs = rootTmp.filePath(QStringLiteral("cmake_reconf_ws"));
  QVERIFY(QDir().mkpath(cmakeWs));
  {
    QFile cmf(QDir(cmakeWs).filePath(QStringLiteral("CMakeLists.txt")));
    QVERIFY(cmf.open(QIODevice::WriteOnly | QIODevice::Text));
    cmf.write("cmake_minimum_required(VERSION 3.16)\nproject(reconf_cmake LANGUAGES C)\nadd_executable(cmake_demo main.c)\n");
    QFile cf(QDir(cmakeWs).filePath(QStringLiteral("main.c")));
    QVERIFY(cf.open(QIODevice::WriteOnly | QIODevice::Text));
    cf.write("int main(void) { return 0; }\n");
  }
  QVERIFY(mw.switchWorkspaceDirectory(cmakeWs));
  buildOutDock->hide();
  QApplication::processEvents();
  reconfAct->trigger();
  QApplication::processEvents();
  QVERIFY(buildOutDock->isVisible());
  QTRY_VERIFY_WITH_TIMEOUT(!buildDock->isBuildRunning(), 15000);
  QVERIFY2(rawLogView->toPlainText().contains(QStringLiteral("cmake -S")),
           qPrintable(QStringLiteral("Expected cmake -S configure command, got:\n%1").arg(rawLogView->toPlainText())));
  QVERIFY2(QFileInfo::exists(QDir(cmakeWs).filePath(QStringLiteral("build/CMakeCache.txt"))),
           "CMake configure must create build/CMakeCache.txt");

  // 1d. Workspace without meson.build or CMakeLists.txt must reveal BuildOutputDock and show an explicit diagnostic.
  const QString soloWs = rootTmp.filePath(QStringLiteral("solo_ws"));
  QVERIFY(QDir().mkpath(soloWs));
  {
    QFile sf(QDir(soloWs).filePath(QStringLiteral("solo.cpp")));
    QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Text));
    sf.write("int main() { return 0; }\n");
  }
  QVERIFY(mw.switchWorkspaceDirectory(soloWs));
  buildOutDock->hide();
  QApplication::processEvents();
  reconfAct->trigger();
  QApplication::processEvents();
  QVERIFY2(buildOutDock->isVisible(),
           "Triggering Reconfigure in a non-Meson/CMake workspace must still show BuildOutputDock with a status diagnostic");
  QVERIFY2(statusLabel->text() != QStringLiteral("Ready") &&
               (rawLogView->toPlainText().contains(QStringLiteral("meson.build"), Qt::CaseInsensitive) ||
                rawLogView->toPlainText().contains(QStringLiteral("CMakeLists.txt"), Qt::CaseInsensitive) ||
                diagTable->rowCount() > 0),
           qPrintable(QStringLiteral("Expected explicit reconfigure diagnostic, status='%1', log='%2'")
                          .arg(statusLabel->text(), rawLogView->toPlainText())));

  // 2. Natural QStyle #MainToolbar sizing (zero magic pixel width math) across perspectives.
  auto* mainTb = mw.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
  auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"));
  auto* extBtn = mainTb ? mainTb->findChild<QToolButton*>(QStringLiteral("qt_toolbar_ext_button")) : nullptr;
  QVERIFY(mainTb != nullptr && rankSpin != nullptr);

  auto verifyNaturalToolbarButtons = [&](const QString& perspName) {
    QVERIFY2(!extBtn || !extBtn->isVisible(),
             qPrintable(QStringLiteral("[%1] #qt_toolbar_ext_button overflowed (sizeHint=%2)")
                            .arg(perspName)
                            .arg(mainTb->sizeHint().width())));
    for (QToolButton* btn : mainTb->findChildren<QToolButton*>()) {
      if (!btn || !btn->isVisible() || btn->objectName() == QLatin1String("qt_toolbar_ext_button")) continue;
      QVERIFY2(btn->minimumWidth() == 0 && btn->maximumWidth() == QWIDGETSIZE_MAX,
               qPrintable(QStringLiteral("[%1] QToolButton %2 ('%3') has manual width clamp min=%4 max=%5")
                              .arg(perspName, btn->objectName(), btn->text())
                              .arg(btn->minimumWidth())
                              .arg(btn->maximumWidth())));
      QVERIFY2(btn->sizeHint().width() > 0 && btn->width() >= btn->sizeHint().width(),
               qPrintable(QStringLiteral("[%1] QToolButton %2 ('%3') clipped: width=%4 < sizeHint=%5")
                              .arg(perspName, btn->objectName(), btn->text())
                              .arg(btn->width())
                              .arg(btn->sizeHint().width())));
    }
    for (QPushButton* btn : mainTb->findChildren<QPushButton*>()) {
      if (!btn || !btn->isVisible()) continue;
      QVERIFY2(btn->minimumWidth() == 0 && btn->maximumWidth() == QWIDGETSIZE_MAX,
               qPrintable(QStringLiteral("[%1] QPushButton %2 ('%3') has manual width clamp min=%4 max=%5")
                              .arg(perspName, btn->objectName(), btn->text())
                              .arg(btn->minimumWidth())
                              .arg(btn->maximumWidth())));
      QVERIFY2(btn->sizeHint().width() > 0 && btn->width() >= btn->sizeHint().width(),
               qPrintable(QStringLiteral("[%1] QPushButton %2 ('%3') clipped: width=%4 < sizeHint=%5")
                              .arg(perspName, btn->objectName(), btn->text())
                              .arg(btn->width())
                              .arg(btn->sizeHint().width())));
    }
  };

  rankSpin->setValue(1);
  mw.setWorkspacePerspective(QStringLiteral("Source"));
  QApplication::processEvents();
  QVERIFY2(mainTb->sizeHint().width() <= 1040,
           qPrintable(QStringLiteral("Source #MainToolbar sizeHint width %1 > 1040").arg(mainTb->sizeHint().width())));
  verifyNaturalToolbarButtons(QStringLiteral("Source"));

  for (const QString& persp : {QStringLiteral("Debug"), QStringLiteral("Binary")}) {
    mw.setWorkspacePerspective(persp);
    QApplication::processEvents();
    QVERIFY2(mainTb->sizeHint().width() <= 1180,
             qPrintable(QStringLiteral("%1 #MainToolbar sizeHint width %2 > 1180").arg(persp).arg(mainTb->sizeHint().width())));
    verifyNaturalToolbarButtons(persp);
  }

  rankSpin->setValue(8);
  mw.setWorkspacePerspective(QStringLiteral("MPI"));
  QApplication::processEvents();
  QVERIFY2(mainTb->sizeHint().width() <= 1180,
           qPrintable(QStringLiteral("MPI #MainToolbar sizeHint width %1 > 1180").arg(mainTb->sizeHint().width())));
  verifyNaturalToolbarButtons(QStringLiteral("MPI"));

  mw.hide();
}
