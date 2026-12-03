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
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolBar>
#include <QToolButton>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "ui/docks/FindInFilesDockWidget.hpp"
#include "ui/docks/TerminalDockWidget.hpp"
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

  auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
  auto* buildDock = mw.findChild<gridlock::ui::BuildDiagnosticsDockWidget*>(QStringLiteral("BuildDiagnosticsDock"));
  auto* findDock = mw.findChild<gridlock::ui::FindInFilesDockWidget*>(QStringLiteral("FindInFilesDock"));
  auto* termDock = mw.findChild<gridlock::ui::TerminalDockWidget*>();
  QVERIFY(bottomTabs && buildDock && findDock && termDock);

  // 1. Unified bottom pane hosting: zero separate BuildOutputDock / FindInFilesDockHost QDockWidgets.
  QVERIFY2(mw.findChild<QDockWidget*>(QStringLiteral("BuildOutputDock")) == nullptr,
           "BuildDiagnosticsDockWidget must live inside #BottomConsoleTabs without a BuildOutputDock QDockWidget");
  QVERIFY2(mw.findChild<QDockWidget*>(QStringLiteral("FindInFilesDockHost")) == nullptr,
           "FindInFilesDockWidget must live inside #BottomConsoleTabs without a FindInFilesDockHost QDockWidget");
  const int buildTabIdx = bottomTabs->indexOf(buildDock);
  const int findTabIdx = bottomTabs->indexOf(findDock);
  QVERIFY2(buildTabIdx >= 0, "BuildDiagnosticsDockWidget must be hosted directly inside #BottomConsoleTabs");
  QVERIFY2(findTabIdx >= 0, "FindInFilesDockWidget must be hosted directly inside #BottomConsoleTabs");

  // Both Build and Find in Files remain reachable across Source, Debug, Binary, and MPI perspectives.
  for (const QString& persp : {QStringLiteral("Source"), QStringLiteral("Debug"),
                               QStringLiteral("Binary"), QStringLiteral("MPI")}) {
    mw.setWorkspacePerspective(persp);
    QApplication::processEvents();
    QVERIFY2(bottomTabs->indexOf(buildDock) >= 0 && bottomTabs->indexOf(findDock) >= 0,
             qPrintable(QStringLiteral("Unified bottom tabs missing in %1 perspective").arg(persp)));
  }
  mw.setWorkspacePerspective(QStringLiteral("Source"));
  QApplication::processEvents();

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
  auto* rawLogView = buildDock->findChild<QPlainTextEdit*>(QStringLiteral("buildRawLogView"));
  auto* toggleRawBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildToggleRawLogBtn"));
  auto* contentSplitter = buildDock->findChild<QSplitter*>(QStringLiteral("buildContentSplitter"));
  QVERIFY(profileCombo && buildBtn && rebuildBtn && reconfBtn && cleanBtn && cancelBtn &&
          errFilterBtn && warnFilterBtn && allFilterBtn && textFilterEdit && diagTable &&
          rawLogView && toggleRawBtn && contentSplitter);

  // 2. Side-by-side Qt::Horizontal splitter layout with collapsible panes.
  QCOMPARE(contentSplitter->orientation(), Qt::Horizontal);
  QVERIFY(contentSplitter->childrenCollapsible());
  QCOMPARE(contentSplitter->widget(0), static_cast<QWidget*>(diagTable));
  QCOMPARE(contentSplitter->widget(1), static_cast<QWidget*>(rawLogView));

  // Trigger non-blocking build on the broken source file: must raise Build tab and never hijack Terminal.
  mw.setWorkspacePerspective(QStringLiteral("MPI"));
  QApplication::processEvents();
  QVERIFY(mw.buildTargetWorkflow());
  QCOMPARE(bottomTabs->currentWidget(), static_cast<QWidget*>(buildDock));
  QTRY_VERIFY_WITH_TIMEOUT(!buildDock->isBuildRunning() && diagTable->rowCount() > 0, 10000);
  QVERIFY(buildDock->errorCount() >= 1);
  QVERIFY2(termDock->lastSentCommand().isEmpty(),
           qPrintable(QStringLiteral("Build must never hijack Terminal; got: %1").arg(termDock->lastSentCommand())));

  // Live diagnostic count badge on Build tab title and ~55%/45% side-by-side split when diagnostics exist.
  const int totalDiagCount = buildDock->errorCount() + buildDock->warningCount();
  QCOMPARE(bottomTabs->tabText(bottomTabs->indexOf(buildDock)),
           QStringLiteral("Build (%1)").arg(totalDiagCount));
  const QList<int> diagSplitSizes = contentSplitter->sizes();
  QVERIFY2(diagSplitSizes.size() == 2 && diagSplitSizes[0] > 0 && diagSplitSizes[1] > 0 &&
               diagSplitSizes[0] >= diagSplitSizes[1],
           qPrintable(QStringLiteral("Expected ~55%%/45%% diagnostic split, got %1 / %2")
                          .arg(diagSplitSizes.value(0))
                          .arg(diagSplitSizes.value(1))));

  // Open editor view must have received diagnostic squiggles.
  auto* sv = mw.sourceCodeView();
  QVERIFY(sv);
  QVERIFY(!sv->diagnostics().isEmpty());

  // Filtering by Errors / All / text updates visible row count and mutually exclusive checked state cleanly.
  const QString dockQss = buildDock->styleSheet();
  const auto activePal = gridlock::core::ThemeManager::activePalette();
  QVERIFY2(dockQss.contains(QStringLiteral(":checked")) &&
               dockQss.contains(QStringLiteral("background-color")) &&
               dockQss.contains(QStringLiteral("border")) &&
               dockQss.contains(activePal.accentHex, Qt::CaseInsensitive),
           "BuildDiagnosticsDockWidget::styleSheet() must explicitly style :checked toggle buttons with ThemeManager::activePalette() background-color and border");

  errFilterBtn->click();
  QApplication::processEvents();
  QVERIFY(errFilterBtn->isChecked());
  QVERIFY(!warnFilterBtn->isChecked());
  QVERIFY(!allFilterBtn->isChecked());
  const int errRows = diagTable->rowCount();
  QVERIFY(errRows >= 1 && errRows == buildDock->errorCount());
  allFilterBtn->click();
  QApplication::processEvents();
  QVERIFY(allFilterBtn->isChecked());
  QVERIFY(!errFilterBtn->isChecked());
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

  // 3. Pre-launch Run without Debugger on broken code must route through Build tab and stay on Build on failure.
  if (auto* po = mw.findChild<QWidget*>(QStringLiteral("ProgramOutputDock"))) {
    bottomTabs->setCurrentWidget(po);
    QApplication::processEvents();
  }
  QVERIFY(!mw.runTargetWithoutDebuggerWorkflow());
  QCOMPARE(bottomTabs->currentWidget(), static_cast<QWidget*>(buildDock));
  QVERIFY(buildDock->errorCount() >= 1);
  QVERIFY(termDock->lastSentCommand().isEmpty());

  // 4. Clean build expands Raw Output (~30%/70%) and resets Build tab title to "Build" without badge.
  {
    QFile f(srcPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
    f.write("int main() { return 0; }\n");
  }
  QVERIFY(mw.rebuildTargetWorkflow());
  QCOMPARE(bottomTabs->currentWidget(), static_cast<QWidget*>(buildDock));
  QTRY_VERIFY_WITH_TIMEOUT(!buildDock->isBuildRunning(), 10000);
  QCOMPARE(buildDock->errorCount(), 0);
  QCOMPARE(buildDock->warningCount(), 0);
  QCOMPARE(bottomTabs->tabText(bottomTabs->indexOf(buildDock)), QStringLiteral("Build"));
  const QList<int> cleanSplitSizes = contentSplitter->sizes();
  QVERIFY2(cleanSplitSizes.size() == 2 && cleanSplitSizes[1] > cleanSplitSizes[0],
           qPrintable(QStringLiteral("Clean build must expand raw log pane, got %1 / %2")
                          .arg(cleanSplitSizes.value(0))
                          .arg(cleanSplitSizes.value(1))));
  QVERIFY(mw.cleanTargetWorkflow());
  QCOMPARE(bottomTabs->currentWidget(), static_cast<QWidget*>(buildDock));
  QTRY_VERIFY_WITH_TIMEOUT(!buildDock->isBuildRunning(), 10000);
  QVERIFY(termDock->lastSentCommand().isEmpty());

  // 5. Raw Log toggle button hides/shows right pane cleanly, and manual splitter resize is preserved across builds.
  QVERIFY(toggleRawBtn->isChecked() && !rawLogView->isHidden());
  toggleRawBtn->click();
  QApplication::processEvents();
  QVERIFY(!toggleRawBtn->isChecked() && rawLogView->isHidden());
  toggleRawBtn->click();
  QApplication::processEvents();
  QVERIFY(toggleRawBtn->isChecked() && !rawLogView->isHidden());

  QVERIFY(!buildDock->isUserAdjustedSplitter());
  const int totalSplitW = std::max(600, contentSplitter->width());
  const int customLeft = totalSplitW / 4;
  const int customRight = totalSplitW - customLeft;
  contentSplitter->setSizes({customLeft, customRight});
  emit contentSplitter->splitterMoved(customLeft, 1);
  QApplication::processEvents();
  QVERIFY(buildDock->isUserAdjustedSplitter());
  const QList<int> beforeUserBuild = contentSplitter->sizes();
  QVERIFY(mw.buildTargetWorkflow());
  QTRY_VERIFY_WITH_TIMEOUT(!buildDock->isBuildRunning(), 10000);
  const QList<int> afterUserBuild = contentSplitter->sizes();
  QVERIFY2(std::abs(afterUserBuild.value(0) - beforeUserBuild.value(0)) <= 8,
           qPrintable(QStringLiteral("Manual user splitter width was overwritten: before=%1 after=%2")
                          .arg(beforeUserBuild.value(0))
                          .arg(afterUserBuild.value(0))));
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

  auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
  auto* buildDock = mw.findChild<gridlock::ui::BuildDiagnosticsDockWidget*>(QStringLiteral("BuildDiagnosticsDock"));
  auto* reconfAct = mw.findChild<QAction*>(QStringLiteral("actionReconfigureBuildDir"));
  auto* progOutDock = mw.findChild<QWidget*>(QStringLiteral("ProgramOutputDock"));
  auto* termDock = mw.findChild<gridlock::ui::TerminalDockWidget*>();
  QVERIFY(bottomTabs != nullptr && buildDock != nullptr && reconfAct != nullptr && progOutDock != nullptr && termDock != nullptr);
  QVERIFY(mw.findChild<QDockWidget*>(QStringLiteral("BuildOutputDock")) == nullptr);
  QVERIFY(bottomTabs->indexOf(buildDock) >= 0);

  auto* profileCombo = buildDock->findChild<QComboBox*>(QStringLiteral("buildProfileCombo"));
  auto* reconfBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockReconfigureBtn"));
  auto* statusLabel = buildDock->findChild<QLabel*>(QStringLiteral("buildStatusLabel"));
  auto* rawLogView = buildDock->findChild<QPlainTextEdit*>(QStringLiteral("buildRawLogView"));
  auto* diagTable = buildDock->findChild<QTableWidget*>(QStringLiteral("buildDiagnosticsTable"));
  QVERIFY(profileCombo && reconfBtn && statusLabel && rawLogView && diagTable);

  QVERIFY(mw.switchWorkspaceDirectory(mesonWs));
  bottomTabs->setCurrentWidget(progOutDock);
  QApplication::processEvents();
  QVERIFY(bottomTabs->currentWidget() != buildDock);
  QVERIFY(!QFileInfo::exists(QDir(mesonWs).filePath(QStringLiteral("builddir/meson-private/coredata.dat"))));

  reconfAct->trigger();
  QApplication::processEvents();
  QVERIFY2(bottomTabs->currentWidget() == buildDock && buildDock->isVisible(),
           "Build tab in #BottomConsoleTabs must activate when Reconfigure Build Directory is triggered");
  QTRY_VERIFY_WITH_TIMEOUT(!buildDock->isBuildRunning(), 15000);
  QVERIFY(termDock->lastSentCommand().isEmpty());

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
  bottomTabs->setCurrentWidget(progOutDock);
  profileCombo->setCurrentText(QStringLiteral("Release"));
  QApplication::processEvents();
  reconfBtn->click();
  QApplication::processEvents();
  QCOMPARE(bottomTabs->currentWidget(), static_cast<QWidget*>(buildDock));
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
  bottomTabs->setCurrentWidget(progOutDock);
  QApplication::processEvents();
  reconfAct->trigger();
  QApplication::processEvents();
  QCOMPARE(bottomTabs->currentWidget(), static_cast<QWidget*>(buildDock));
  QTRY_VERIFY_WITH_TIMEOUT(!buildDock->isBuildRunning(), 15000);
  QVERIFY2(rawLogView->toPlainText().contains(QStringLiteral("cmake -S")),
           qPrintable(QStringLiteral("Expected cmake -S configure command, got:\n%1").arg(rawLogView->toPlainText())));
  QVERIFY2(QFileInfo::exists(QDir(cmakeWs).filePath(QStringLiteral("build/CMakeCache.txt"))),
           "CMake configure must create build/CMakeCache.txt");

  // 1d. Workspace without meson.build or CMakeLists.txt must activate Build tab and show an explicit diagnostic.
  const QString soloWs = rootTmp.filePath(QStringLiteral("solo_ws"));
  QVERIFY(QDir().mkpath(soloWs));
  {
    QFile sf(QDir(soloWs).filePath(QStringLiteral("solo.cpp")));
    QVERIFY(sf.open(QIODevice::WriteOnly | QIODevice::Text));
    sf.write("int main() { return 0; }\n");
  }
  QVERIFY(mw.switchWorkspaceDirectory(soloWs));
  bottomTabs->setCurrentWidget(progOutDock);
  QApplication::processEvents();
  reconfAct->trigger();
  QApplication::processEvents();
  QVERIFY2(bottomTabs->currentWidget() == buildDock && buildDock->isVisible(),
           "Triggering Reconfigure in a non-Meson/CMake workspace must activate Build tab with a status diagnostic");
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
