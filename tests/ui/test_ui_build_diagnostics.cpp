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
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QShortcut>
#include <QSignalSpy>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/docks/BreakpointsDockWidget.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "ui/docks/FindInFilesDockWidget.hpp"
#include "ui/docks/PluginReportDockWidget.hpp"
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
  sv->setCursorPosition(1, 0);
  emit diagTable->cellActivated(0, 0);
  QApplication::processEvents();
  QCOMPARE(sv->currentLineNumber(), targetLine);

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

  // 6. UX-051, UX-077 & UX-082: Two-row Build Diagnostics toolbar, Q_INVOKABLE reloadStyle(), and button tooltips.
  auto* row1BuildBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockBuildBtn"));
  auto* row1CancelBtn = buildDock->findChild<QPushButton*>(QStringLiteral("buildDockCancelBtn"));
  auto* row2FilterEdit = buildDock->findChild<QLineEdit*>(QStringLiteral("buildFilterEdit"));
  QVERIFY(row1BuildBtn != nullptr && row1CancelBtn != nullptr && row2FilterEdit != nullptr);
  QVERIFY2(row2FilterEdit->geometry().top() >= row1BuildBtn->geometry().bottom() - 2,
           "Build Diagnostics filter input must sit on the second toolbar row below Build controls");
  QVERIFY(!row1BuildBtn->toolTip().isEmpty());
  QVERIFY(!row1CancelBtn->isEnabled());
  QVERIFY(row1CancelBtn->toolTip().contains(QStringLiteral("idle"), Qt::CaseInsensitive));
  QVERIFY(QMetaObject::invokeMethod(buildDock, "reloadStyle", Qt::DirectConnection));

  // 7. UX-063: PluginReportDockWidget enables tab scroll buttons, Qt::ElideRight, and font-scaled QSS.
  {
    gridlock::ui::PluginReportDockWidget reportDock;
    auto* tabs = reportDock.findChild<QTabWidget*>(QStringLiteral("pluginReportTabWidget"));
    QVERIFY(tabs != nullptr && tabs->tabBar() != nullptr);
    QVERIFY(tabs->tabBar()->usesScrollButtons());
    QCOMPARE(tabs->tabBar()->elideMode(), Qt::ElideRight);
    auto* container = reportDock.findChild<QWidget*>(QStringLiteral("pluginReportContainer"));
    QVERIFY(container != nullptr);
    QVERIFY(!container->styleSheet().contains(QStringLiteral("max-height: 24px")));
  }

  // 8. UX-065 & UX-077: BreakpointsDockWidget compact "+ Add", Enter/Delete shortcuts, and complete QSS.
  {
    gridlock::ui::BreakpointsDockWidget bpDock;
    auto* addBtn = bpDock.findChild<QPushButton*>(QStringLiteral("addFunctionBreakpointBtn"));
    auto* tree = bpDock.findChild<QTreeWidget*>(QStringLiteral("breakpointsListWidget"));
    QVERIFY(addBtn != nullptr && tree != nullptr);
    QCOMPARE(addBtn->text(), QStringLiteral("+ Add"));
    QVERIFY(!addBtn->toolTip().isEmpty());

    QVERIFY(bpDock.styleSheet().contains(QStringLiteral("alternate-background-color")));
    QVERIFY(bpDock.styleSheet().contains(QStringLiteral("::item:selected")));
    QVERIFY(bpDock.styleSheet().contains(QStringLiteral("QHeaderView::section")));
    QVERIFY(bpDock.styleSheet().contains(QStringLiteral(":disabled")));

    gridlock::core::BreakpointConfig lineCfg;
    lineCfg.file = srcPath;
    lineCfg.line = 12;
    lineCfg.enabled = true;
    bpDock.setLineBreakpoints({lineCfg});
    QCOMPARE(tree->topLevelItemCount(), 1);
    tree->setCurrentItem(tree->topLevelItem(0));

    QSignalSpy navSpy(&bpDock, &gridlock::ui::BreakpointsDockWidget::lineBreakpointNavigateRequested);
    emit tree->itemActivated(tree->topLevelItem(0), 0);
    QCOMPARE(navSpy.count(), 1);
    QCOMPARE(navSpy.at(0).at(0).toString(), srcPath);
    QCOMPARE(navSpy.at(0).at(1).toInt(), 12);

    QSignalSpy rmSpy(&bpDock, &gridlock::ui::BreakpointsDockWidget::lineBreakpointRemoveRequested);
    auto* delShortcut = tree->findChild<QShortcut*>();
    QVERIFY(delShortcut != nullptr);
    QCOMPARE(delShortcut->key(), QKeySequence(QKeySequence::Delete));
    QCOMPARE(delShortcut->context(), Qt::WidgetWithChildrenShortcut);
    emit delShortcut->activated();
    QCOMPARE(rmSpy.count(), 1);
    QCOMPARE(rmSpy.at(0).at(0).toString(), srcPath);
    QCOMPARE(rmSpy.at(0).at(1).toInt(), 12);
  }
}

