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
#include <QListWidget>
#include <QMetaObject>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QShortcut>
#include <QSignalSpy>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QHeaderView>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextBrowser>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>

#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/docks/BreakpointsDockWidget.hpp"
#include "ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "ui/docks/CallStackDockWidget.hpp"
#include "ui/docks/FindInFilesDockWidget.hpp"
#include "ui/docks/PluginReportDockWidget.hpp"
#include "ui/docks/TerminalDockWidget.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/ExpressionEvaluatorWidget.hpp"
#include "ui/widgets/OpenMpInspectorWidget.hpp"
#include "ui/widgets/ReferenceManualWidget.hpp"
#include "ui/widgets/console/GdbConsoleWidget.hpp"
#include "ui/widgets/console/HpcConsoleWidget.hpp"
#include "ui/widgets/mpi/CollectiveAlignmentWidget.hpp"
#include "ui/widgets/mpi/DifferentialGrid.hpp"
#include "ui/widgets/mpi/MpiDiagnosticsWidget.hpp"
#include "ui/widgets/mpi/MpiMessageQueueWidget.hpp"
#include "ui/widgets/mpi/MpiNetworkLogWidget.hpp"
#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
#include "ui/widgets/plugins/PluginPlaygroundSidebarWidget.hpp"
#endif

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
  gridlock::core::ConfigManager::instance().trustWorkspace(wsDir.path());
  mw.loadSourceFile(srcPath);
  QApplication::processEvents();

  auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
  auto* buildDock = mw.findChild<gridlock::ui::BuildDiagnosticsDockWidget*>(QStringLiteral("BuildDiagnosticsDock"));
  auto* findDock = mw.findInFilesDock();
  auto* termDock = mw.terminalDock();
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
  QVERIFY2(row2FilterEdit->geometry().top() >= row1BuildBtn->geometry().bottom(),
           "Build Diagnostics filter input must sit on the second toolbar row below Build controls");
  QVERIFY(!row1BuildBtn->toolTip().isEmpty());
  QVERIFY(!row1CancelBtn->isEnabled());
  QVERIFY(row1CancelBtn->toolTip().contains(QStringLiteral("idle"), Qt::CaseInsensitive));
  QVERIFY(QMetaObject::invokeMethod(buildDock, "reloadStyle", Qt::DirectConnection));

  // 7. UX-063: PluginReportDockWidget enables tab scroll buttons, Qt::ElideRight, and font-scaled QSS.
  {
    gridlock::ui::PluginReportDockWidget reportDock;
    auto* tabs = reportDock.tabWidget();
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
    QVERIFY(!tree->property("emptyStateText").toString().isEmpty());
  }

  // 9. UX-050, UX-068, UX-069 & UX-075: Compact two-row MPI Diagnostics header + non-duplicate activation,
  //    VariablesDockWidget idle rank-selector hiding + empty-state guidance, BuildDiagnostics severity colors,
  //    and font-scaled control/row heights across docks and consoles.
  {
    gridlock::ui::MpiDiagnosticsWidget mpiDiag;
    mpiDiag.resize(760, 400);
    mpiDiag.show();
    QApplication::processEvents();
    auto* modeRow = mpiDiag.findChild<QWidget*>(QStringLiteral("mpiDiagnosticsModeRow"));
    auto* statusRow = mpiDiag.findChild<QWidget*>(QStringLiteral("mpiDiagnosticsStatusRow"));
    auto* headerBar = mpiDiag.findChild<QWidget*>(QStringLiteral("mpiDiagnosticsHeaderBar"));
    auto* waitTbl = mpiDiag.findChild<QTableWidget*>(QStringLiteral("mpiRankWaitTable"));
    QVERIFY(modeRow && statusRow && headerBar && waitTbl);
    QVERIFY(headerBar->maximumHeight() == QWIDGETSIZE_MAX);
    QVERIFY(statusRow->geometry().top() >= modeRow->geometry().bottom());
    for (QLabel* lbl : headerBar->findChildren<QLabel*>()) {
      QVERIFY(!lbl->text().contains(QStringLiteral("MPI COLLECTIVE & WAIT-FOR GRAPH TELEMETRY")));
    }

    mpiDiag.beginLiveSession(4);
    QSignalSpy jumpSpy(&mpiDiag, &gridlock::ui::MpiDiagnosticsWidget::jumpToFrameRequested);
    emit waitTbl->cellClicked(1, 0);
    emit waitTbl->cellDoubleClicked(1, 0);
    QCOMPARE(jumpSpy.count(), 0);
    emit waitTbl->cellActivated(1, 0);
    QCOMPARE(jumpSpy.count(), 1);
    QCOMPARE(jumpSpy.at(0).at(0).toInt(), 1);

    // UX-075: VariablesDockWidget hides Scope/Rank selector when idle (count == 0) and exposes empty-state text.
    gridlock::VariablesDockWidget idleVars;
    idleVars.resize(420, 320);
    idleVars.show();
    QApplication::processEvents();
    auto* varRank = idleVars.findChild<QComboBox*>(QStringLiteral("variablesRankSelector"));
    auto* varScope = idleVars.findChild<QLabel*>(QStringLiteral("variablesScopeLabel"));
    auto* varTree = idleVars.findChild<QTreeView*>();
    QVERIFY(varRank && varScope && varTree);
    QVERIFY(varRank->isHidden() && varScope->isHidden());
    QVERIFY(!varTree->property("emptyStateText").toString().isEmpty());

    // UX-075: BuildDiagnosticsDockWidget empty-state text + Error/Warning severity foreground colors.
    gridlock::ui::BuildDiagnosticsDockWidget standaloneBuild;
    auto* bTbl = standaloneBuild.findChild<QTableWidget*>(QStringLiteral("buildDiagnosticsTable"));
    QVERIFY(bTbl != nullptr);
    QVERIFY(!bTbl->property("emptyStateText").toString().isEmpty());
    gridlock::core::CompilerDiagnostic errDiag;
    errDiag.severity = gridlock::core::DiagnosticSeverity::Error;
    errDiag.filePath = srcPath;
    errDiag.line = 4;
    errDiag.message = QStringLiteral("expected ';'");
    gridlock::core::CompilerDiagnostic warnDiag;
    warnDiag.severity = gridlock::core::DiagnosticSeverity::Warning;
    warnDiag.filePath = srcPath;
    warnDiag.line = 3;
    warnDiag.message = QStringLiteral("unused variable");
    standaloneBuild.setPluginDiagnostics({errDiag, warnDiag});
    QCOMPARE(bTbl->rowCount(), 2);
    const auto pal = gridlock::core::ThemeManager::activePalette();
    QCOMPARE(bTbl->item(0, 0)->foreground().color(), QColor(pal.errorHex));
    QCOMPARE(bTbl->item(1, 0)->foreground().color(), QColor(pal.warningHex));

    // UX-068 & UX-075: Font-scaled row/control heights and empty-state guidance on CallStack + MpiNetworkLog.
    gridlock::ui::CallStackDockWidget csDock;
    gridlock::ui::MpiNetworkLogWidget netLog(QStringLiteral("Network Log"));
    gridlock::ui::GdbConsoleWidget gdbCon;
    gridlock::ui::ExpressionEvaluatorWidget exprEval;
    gridlock::ui::OpenMpInspectorWidget ompInsp;
    gridlock::ui::ReferenceManualWidget refMan;
    auto* csTbl = csDock.findChild<QTableWidget*>(QStringLiteral("callStackTable"));
    auto* netTbl = netLog.findChild<QTableWidget*>(QStringLiteral("mpiNetworkLogTable"));
    QVERIFY(csTbl && netTbl);
    QVERIFY(!csTbl->property("emptyStateText").toString().isEmpty());
    QVERIFY(!netTbl->property("emptyStateText").toString().isEmpty());

    auto& tm = gridlock::core::ThemeManager::instance();
    QSettings fontSettings(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    const QVariant prevUiPtVar = fontSettings.value(QStringLiteral("appearance/ui_font_size"));
    const auto restoreFont = qScopeGuard([&]() {
      QSettings rs(gridlock::core::ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
      if (prevUiPtVar.isValid()) rs.setValue(QStringLiteral("appearance/ui_font_size"), prevUiPtVar);
      else rs.remove(QStringLiteral("appearance/ui_font_size"));
      rs.sync();
      tm.applyThemeAndFonts();
    });
    fontSettings.setValue(QStringLiteral("appearance/ui_font_size"), 16);
    fontSettings.sync();
    tm.applyThemeAndFonts();
    csDock.reloadStyle();
    netLog.reloadStyle();
    gdbCon.reloadStyle();
    exprEval.reloadStyle();
    ompInsp.reloadStyle();
    refMan.reloadStyle();
    const int expectedMinH = QFontMetrics(tm.uiFont()).height() + 6;
    QVERIFY2(expectedMinH > 26, qPrintable(QStringLiteral("expectedMinH=%1").arg(expectedMinH)));
    QVERIFY2(csTbl->verticalHeader()->defaultSectionSize() >= expectedMinH,
             qPrintable(QStringLiteral("CallStack row=%1 expected>=%2")
                            .arg(csTbl->verticalHeader()->defaultSectionSize())
                            .arg(expectedMinH)));
    QVERIFY2(netTbl->verticalHeader()->defaultSectionSize() >= expectedMinH,
             qPrintable(QStringLiteral("NetLog row=%1 expected>=%2")
                            .arg(netTbl->verticalHeader()->defaultSectionSize())
                            .arg(expectedMinH)));
    auto* csThreadCombo = csDock.findChild<QComboBox*>(QStringLiteral("threadSelectorCombo"));
    QVERIFY(csThreadCombo && csThreadCombo->minimumHeight() >= expectedMinH);
  }

  // 10. UX-055, UX-058, UX-059 & UX-061: DifferentialGrid polarity refresh, MpiDiagnostics immediate deadlock
  //     row error styling + contextual filter visibility, and CollectiveAlignment idle muted + live theme restyle.
  {
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString savedTheme = tm.activeThemeId();
    const auto restoreTheme = qScopeGuard([&]() { tm.applyTheme(savedTheme, false); });

    // UX-055: DifferentialGrid uses ThemePalette tokens and refreshes divergent / Out of Scope cells on theme switch.
    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    gridlock::ui::DifferentialGrid diffGrid;
    diffGrid.updateVariableDisplay(0, QStringLiteral("val"), QStringLiteral("10"));
    diffGrid.updateVariableDisplay(1, QStringLiteral("val"), QStringLiteral("10"));
    diffGrid.updateVariableDisplay(2, QStringLiteral("val"), QStringLiteral("99"));
    diffGrid.updateVariableDisplay(3, QStringLiteral("other"), QStringLiteral("<Out of Scope>"));
    const auto darkPal = tm.activePalette();
    QCOMPARE(diffGrid.item(3, 1)->background().color(), QColor(darkPal.errorBgHex));
    QCOMPARE(diffGrid.item(3, 1)->foreground().color(), QColor(darkPal.errorHex));
    QCOMPARE(diffGrid.item(4, 2)->foreground().color(), QColor(darkPal.mutedTextHex));
    QCOMPARE(diffGrid.palette().color(QPalette::AlternateBase), QColor(darkPal.altRowHex));

    tm.applyTheme(QStringLiteral("daylight_light"), false);
    diffGrid.reloadStyle();
    const auto lightPal = tm.activePalette();
    QCOMPARE(diffGrid.item(3, 1)->background().color(), QColor(lightPal.errorBgHex));
    QCOMPARE(diffGrid.item(3, 1)->foreground().color(), QColor(lightPal.errorHex));
    QCOMPARE(diffGrid.item(4, 2)->foreground().color(), QColor(lightPal.mutedTextHex));
    QCOMPARE(diffGrid.palette().color(QPalette::AlternateBase), QColor(lightPal.altRowHex));

    // UX-058 & UX-061: Immediate deadlock error styling, ::item:selected QSS, and contextual m_filterEdit visibility.
    gridlock::ui::MpiDiagnosticsWidget diag;
    diag.resize(760, 420);
    diag.show();
    QApplication::processEvents();
    auto* filterEdit = diag.findChild<QLineEdit*>(QStringLiteral("mpiDiagnosticsFilterEdit"));
    auto* waitTbl = diag.findChild<QTableWidget*>(QStringLiteral("mpiRankWaitTable"));
    QVERIFY(filterEdit && waitTbl);
    QVERIFY(waitTbl->styleSheet().contains(QStringLiteral("::item:selected")));
    QVERIFY(!filterEdit->isHidden());

    diag.setActiveSubView(gridlock::ui::MpiDiagnosticsWidget::DiagnosticsSubView::NetworkLog);
    QApplication::processEvents();
    QVERIFY(filterEdit->isHidden());
    diag.setActiveSubView(gridlock::ui::MpiDiagnosticsWidget::DiagnosticsSubView::OpenMpInspector);
    QApplication::processEvents();
    QVERIFY(filterEdit->isHidden());
    diag.setActiveSubView(gridlock::ui::MpiDiagnosticsWidget::DiagnosticsSubView::CollectiveAlignment);
    QApplication::processEvents();
    QVERIFY(filterEdit->isHidden());
    diag.setActiveSubView(gridlock::ui::MpiDiagnosticsWidget::DiagnosticsSubView::MessageQueues);
    QApplication::processEvents();
    QVERIFY(!filterEdit->isHidden());
    diag.setActiveSubView(gridlock::ui::MpiDiagnosticsWidget::DiagnosticsSubView::DeadlockAnalyzer);
    QApplication::processEvents();
    QVERIFY(!filterEdit->isHidden());

    diag.beginLiveSession(2);
    gridlock::core::DeadlockInfo dlInfo;
    dlInfo.rankId = 1;
    dlInfo.blockedFunction = QStringLiteral("MPI_Send");
    dlInfo.reason = QStringLiteral("Circular send wait");
    dlInfo.file = srcPath;
    dlInfo.line = 12;
    diag.onDeadlockDetected(dlInfo);
    QCOMPARE(waitTbl->item(1, 1)->foreground().color(), QColor(lightPal.errorHex));
    QCOMPARE(waitTbl->item(1, 1)->background().color(), QColor(lightPal.errorBgHex));
    QVERIFY(waitTbl->item(1, 1)->font().bold());
    QCOMPARE(waitTbl->item(0, 1)->background(), QBrush());

    // UX-059: CollectiveAlignmentWidget uses mutedTextHex when idle and refreshes cells on live theme switch.
    gridlock::ui::CollectiveAlignmentWidget coll;
    QVERIFY(coll.summaryLabel()->styleSheet().contains(lightPal.mutedTextHex, Qt::CaseInsensitive));
    gridlock::core::CollectiveAlignmentGroup grp;
    grp.callerLocation = QStringLiteral("solver.cpp:42");
    grp.collective = QStringLiteral("MPI_Bcast");
    grp.rankSetLabel = QStringLiteral("Ranks 0-1");
    grp.status = QStringLiteral("MISMATCH");
    grp.ranks = {0, 1};
    grp.isMismatch = true;
    coll.updateGroups({grp}, true);
    QCOMPARE(coll.tableWidget()->item(0, 1)->foreground().color(), QColor(lightPal.errorHex));
    QCOMPARE(coll.tableWidget()->item(0, 1)->background().color(), QColor(lightPal.errorBgHex));

    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    coll.reloadStyle();
    QCOMPARE(coll.tableWidget()->item(0, 1)->foreground().color(), QColor(darkPal.errorHex));
    QCOMPARE(coll.tableWidget()->item(0, 1)->background().color(), QColor(darkPal.errorBgHex));

    // 11. UX-062, UX-070, UX-074 & UX-079: MpiMessageQueueWidget Tab-0 filter pills, OpenMpInspectorWidget
    //     disabled QSS + tooltips, TerminalDockWidget Ctrl+V passthrough + initial light theme, and MpiNetworkLog polish.
    {
      gridlock::ui::MpiMessageQueueWidget mq;
      mq.resize(640, 360);
      mq.show();
      QApplication::processEvents();
      auto* tabs = mq.findChild<QTabWidget*>(QStringLiteral("mpiMpirQueueTabs"));
      auto* allBtn = mq.findChild<QPushButton*>(QStringLiteral("mpiQueueFilterAllBtn"));
      auto* strip = mq.findChild<QWidget*>(QStringLiteral("mpiQueueSummaryStrip"));
      QVERIFY(tabs && allBtn && strip);
      QVERIFY(!allBtn->isHidden());
      QVERIFY(strip->maximumHeight() == QWIDGETSIZE_MAX);
      QVERIFY(allBtn->maximumHeight() == QWIDGETSIZE_MAX);
      tabs->setCurrentIndex(1);
      QApplication::processEvents();
      QVERIFY(allBtn->isHidden());
      tabs->setCurrentIndex(0);
      QApplication::processEvents();
      QVERIFY(!allBtn->isHidden());

      gridlock::ui::OpenMpInspectorWidget omp;
      auto* focusBtn = omp.findChild<QPushButton*>(QStringLiteral("openMpFocusThreadBtn"));
      auto* syncBtn = omp.findChild<QPushButton*>(QStringLiteral("openMpSyncTeamBtn"));
      QVERIFY(focusBtn && syncBtn);
      QVERIFY(!focusBtn->isEnabled() && !syncBtn->isEnabled());
      QVERIFY(focusBtn->toolTip().contains(QStringLiteral("Disabled"), Qt::CaseInsensitive));
      QVERIFY(syncBtn->toolTip().contains(QStringLiteral("Disabled"), Qt::CaseInsensitive));
      QVERIFY(omp.styleSheet().contains(QStringLiteral(":disabled")));

      gridlock::ui::MpiNetworkLogWidget netLog(QStringLiteral("Network Log"));
      auto* netFilter = netLog.findChild<QLineEdit*>(QStringLiteral("mpiNetworkLogFilterEdit"));
      auto* netDir = netLog.findChild<QComboBox*>(QStringLiteral("mpiNetworkDirectionCombo"));
      auto* netClr = netLog.findChild<QPushButton*>(QStringLiteral("mpiNetworkClearBtn"));
      auto* netTbl = netLog.findChild<QTableWidget*>(QStringLiteral("mpiNetworkLogTable"));
      QVERIFY(netFilter && netDir && netClr && netTbl);
      QVERIFY(netFilter->isClearButtonEnabled());
      QVERIFY(!netFilter->toolTip().isEmpty() && !netDir->toolTip().isEmpty() && !netClr->toolTip().isEmpty());
      QVERIFY(netTbl->styleSheet().contains(QStringLiteral("alternate-background-color")));
      QVERIFY(netTbl->styleSheet().contains(QStringLiteral("::item:selected")));

      tm.applyTheme(QStringLiteral("daylight_light"), false);
      gridlock::ui::TerminalDockWidget lightTerm(QStringLiteral("Terminal"));
      QVERIFY(!lightTerm.colorScheme().isEmpty());
      QCOMPARE(lightTerm.activeBackgroundColor().name().toLower(),
               tm.paletteForTheme(QStringLiteral("daylight_light")).canvasHex.toLower());
      QObject* termFilterObj = &lightTerm;
      QKeyEvent ctrlVEv(QEvent::KeyPress, Qt::Key_V, Qt::ControlModifier);
      QVERIFY2(!termFilterObj->eventFilter(&lightTerm, &ctrlVEv),
               "Plain Ctrl+V must pass through to the terminal PTY (e.g. Vim Visual Block)");
      QKeyEvent ctrlShiftVEv(QEvent::KeyPress, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
      QVERIFY2(termFilterObj->eventFilter(&lightTerm, &ctrlShiftVEv),
               "Ctrl+Shift+V must trigger clipboard paste inside TerminalDockWidget");
    }

    // 12. UX-054, UX-057, UX-071, UX-072 & UX-078: ReferenceManual live theme HTML + Man Pages search button
    //     + activated quick-topic reload, ExpressionEvaluator history/empty-disable/All-Ranks-default/theme re-render,
    //     and PluginPlaygroundSidebar concise buttons + selected QSS + error-colored logs.
    {
      tm.applyTheme(QStringLiteral("daylight_light"), false);
      gridlock::ui::ReferenceManualWidget refManual;
      refManual.resize(780, 420);
      refManual.show();
      QApplication::processEvents();

      QVERIFY(refManual.lookupSymbol(QStringLiteral("MPI_Init")));
      auto* docBrowser = refManual.findChild<QTextBrowser*>(QStringLiteral("docsetTextBrowser"));
      auto* manBrowser = refManual.findChild<QTextBrowser*>(QStringLiteral("manPageTextBrowser"));
      auto* manModeBtn = refManual.findChild<QPushButton*>(QStringLiteral("refManPagesModeBtn"));
      auto* manSearchBtn = refManual.findChild<QPushButton*>(QStringLiteral("manPageSearchBtn"));
      auto* quickCombo = refManual.findChild<QComboBox*>(QStringLiteral("refQuickTopicCombo"));
      QVERIFY(docBrowser && manBrowser && manModeBtn && manSearchBtn && quickCombo);
      QVERIFY(docBrowser->toHtml().contains(lightPal.canvasHex, Qt::CaseInsensitive));
      QVERIFY(manBrowser->toHtml().contains(lightPal.canvasHex, Qt::CaseInsensitive));
      QVERIFY(manSearchBtn->isHidden());

      // Switch to dark theme and verify both Docsets and Man Pages HTML re-render with dark canvas hex.
      tm.applyTheme(QStringLiteral("gridlock_slate"), false);
      refManual.reloadStyle();
      QVERIFY(docBrowser->toHtml().contains(darkPal.canvasHex, Qt::CaseInsensitive));
      QVERIFY(manBrowser->toHtml().contains(darkPal.canvasHex, Qt::CaseInsensitive));

      // Switch to Man Pages mode -> Search button becomes visible; re-activating Quick Topic index 0 reloads MPI_Init.
      manModeBtn->click();
      QApplication::processEvents();
      QVERIFY(!manSearchBtn->isHidden());
      QMetaObject::invokeMethod(quickCombo, "activated", Q_ARG(int, 0));
      QApplication::processEvents();
      QVERIFY(docBrowser->toPlainText().contains(QStringLiteral("MPI_Init")));

      // Verify bundled docs/reference/*.md language guides render offline with theme polarity awareness.
      QVERIFY(refManual.lookupSymbol(QStringLiteral("ref:cpp")));
      QVERIFY(!docBrowser->toPlainText().trimmed().isEmpty());
      QVERIFY(docBrowser->toHtml().contains(darkPal.canvasHex, Qt::CaseInsensitive));
      QVERIFY(refManual.lookupSymbol(QStringLiteral("ref:fortran")));
      QVERIFY(!docBrowser->toPlainText().trimmed().isEmpty());
      QVERIFY(docBrowser->toHtml().contains(darkPal.canvasHex, Qt::CaseInsensitive));
      QVERIFY(refManual.lookupSymbol(QStringLiteral("ref:slurm")));
      QVERIFY(!docBrowser->toPlainText().trimmed().isEmpty());
      QVERIFY(docBrowser->toHtml().contains(darkPal.canvasHex, Qt::CaseInsensitive));

      // UX-072: ExpressionEvaluatorWidget defaults to All Ranks only, disables actions when empty,
      // supports Up/Down history recall, and re-renders cached multi-rank HTML on theme change.
      gridlock::ui::ExpressionEvaluatorWidget evalWidget;
      auto* evalRankCombo = evalWidget.findChild<QComboBox*>(QStringLiteral("evaluatorRankCombo"));
      auto* evalInput = evalWidget.findChild<QLineEdit*>(QStringLiteral("evaluatorInputEdit"));
      auto* evalSubmit = evalWidget.findChild<QPushButton*>(QStringLiteral("evaluatorSubmitBtn"));
      auto* evalWatch = evalWidget.findChild<QPushButton*>(QStringLiteral("evaluatorPromoteWatchBtn"));
      auto* evalHistory = evalWidget.findChild<QPlainTextEdit*>(QStringLiteral("evaluatorHistoryArea"));
      QVERIFY(evalRankCombo && evalInput && evalSubmit && evalWatch && evalHistory);
      QCOMPARE(evalRankCombo->count(), 1);
      QCOMPARE(evalRankCombo->itemData(0).toInt(), -1);
      QVERIFY(!evalSubmit->isEnabled() && !evalWatch->isEnabled());

      evalWidget.setAvailableRankCount(4);
      QCOMPARE(evalRankCombo->count(), 5);
      evalWidget.setAvailableRankCount(1);
      QCOMPARE(evalRankCombo->count(), 1);

      QSignalSpy evalSpy(&evalWidget, &gridlock::ui::ExpressionEvaluatorWidget::evaluateRequested);
      evalInput->setText(QStringLiteral("rank * 2"));
      QVERIFY(evalSubmit->isEnabled() && evalWatch->isEnabled());
      evalSubmit->click();
      QCOMPARE(evalSpy.count(), 1);
      evalInput->setText(QStringLiteral("rank + 1"));
      evalSubmit->click();
      QCOMPARE(evalSpy.count(), 2);

      evalInput->setText(QStringLiteral("draft"));
      QKeyEvent upEv1(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
      QVERIFY(static_cast<QObject*>(&evalWidget)->eventFilter(evalInput, &upEv1));
      QCOMPARE(evalInput->text(), QStringLiteral("rank + 1"));
      QKeyEvent upEv2(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
      QVERIFY(static_cast<QObject*>(&evalWidget)->eventFilter(evalInput, &upEv2));
      QCOMPARE(evalInput->text(), QStringLiteral("rank * 2"));
      QKeyEvent downEv1(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
      QVERIFY(static_cast<QObject*>(&evalWidget)->eventFilter(evalInput, &downEv1));
      QCOMPARE(evalInput->text(), QStringLiteral("rank + 1"));
      QKeyEvent downEv2(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
      QVERIFY(static_cast<QObject*>(&evalWidget)->eventFilter(evalInput, &downEv2));
      QCOMPARE(evalInput->text(), QStringLiteral("draft"));

      evalWidget.beginMultiRankEvaluation(QStringLiteral("rank"), {0, 1});
      evalWidget.appendResult(0, QStringLiteral("rank"), QStringLiteral("0"));
      evalWidget.appendResult(1, QStringLiteral("rank"), QStringLiteral("1"));
      QVERIFY(evalHistory->toPlainText().contains(QStringLiteral("[DIVERGENT]")));
      tm.applyTheme(QStringLiteral("daylight_light"), false);
      evalWidget.reloadStyle();
      QVERIFY(evalHistory->document()->toHtml().contains(lightPal.errorHex, Qt::CaseInsensitive));

#ifdef GRIDLOCK_ENABLE_PLUGIN_PLAYGROUND
      // UX-078: PluginPlaygroundSidebarWidget concise labels, templateList ::item:selected QSS, and error-colored log.
      gridlock::ui::PluginPlaygroundSidebarWidget pgSidebar;
      auto* loadBtn = pgSidebar.findChild<QPushButton*>(QStringLiteral("playgroundLoadFileBtn"));
      auto* saveBtn = pgSidebar.findChild<QPushButton*>(QStringLiteral("playgroundSaveFileButton"));
      auto* unloadBtn = pgSidebar.findChild<QPushButton*>(QStringLiteral("playgroundUnloadBtn"));
      auto* logView = pgSidebar.findChild<QPlainTextEdit*>(QStringLiteral("playgroundLogView"));
      QVERIFY(loadBtn && saveBtn && unloadBtn && logView);
      QCOMPARE(loadBtn->text(), QStringLiteral("Load..."));
      QCOMPARE(saveBtn->text(), QStringLiteral("Save..."));
      QVERIFY(!loadBtn->toolTip().isEmpty() && !saveBtn->toolTip().isEmpty() && !unloadBtn->toolTip().isEmpty());
      QVERIFY(pgSidebar.styleSheet().contains(QStringLiteral("playgroundTemplateList::item:selected")));
      pgSidebar.appendLog(QStringLiteral("syntax error on line 4"), true);
      QVERIFY(pgSidebar.logText().contains(QStringLiteral("[ERR] syntax error on line 4")));
      const QTextBlock errBlock = logView->document()->firstBlock();
      QVERIFY(errBlock.isValid());
      QTextCursor c(errBlock);
      c.movePosition(QTextCursor::Right);
      QCOMPARE(c.charFormat().foreground().color(), QColor(lightPal.errorHex));
#endif
    }

    // 13. UX-053, UX-056, UX-064 & UX-081: HpcConsoleWidget two-row toolbar preserving search width,
    //     live theme refresh of table rows/HTML list/combo icons, hover accentTextHex QSS, and cancel path.
    {
      tm.applyTheme(QStringLiteral("gridlock_slate"), false);
      gridlock::ui::HpcConsoleWidget hpc;
      hpc.resize(540, 320);
      hpc.show();
      QApplication::processEvents();
      hpc.cancelActiveSearch();

      auto* row1 = hpc.findChild<QWidget*>(QStringLiteral("hpcToolbarRow1"));
      auto* row2 = hpc.findChild<QWidget*>(QStringLiteral("hpcToolbarRow2"));
      auto* searchEdit = hpc.findChild<QLineEdit*>(QStringLiteral("packageSearchInput"));
      auto* submitBtn = hpc.findChild<QPushButton*>(QStringLiteral("packageSearchSubmitBtn"));
      auto* statusCombo = hpc.findChild<QComboBox*>(QStringLiteral("packageStatusFilterCombo"));
      auto* pkgTable = hpc.findChild<QTableWidget*>(QStringLiteral("packageManagerTable"));
      auto* listBrowser = hpc.findChild<QTextBrowser*>(QStringLiteral("packageManagerListBrowser"));
      QVERIFY(row1 && row2 && searchEdit && submitBtn && statusCombo && pkgTable && listBrowser);
      QVERIFY2(row1->geometry().bottom() <= row2->geometry().top(),
               "HpcConsoleWidget toolbar must stack into two rows");
      QVERIFY2(searchEdit->width() >= hpc.width() / 3,
               qPrintable(QStringLiteral("Expected search input >= %1px (1/3 of %2px dock), got %3")
                              .arg(hpc.width() / 3).arg(hpc.width()).arg(searchEdit->width())));
      QCOMPARE(searchEdit->maximumHeight(), QWIDGETSIZE_MAX);
      QCOMPARE(submitBtn->maximumHeight(), QWIDGETSIZE_MAX);

      const QString hoverRuleDark =
          QStringLiteral("QPushButton#packageSearchSubmitBtn:hover { background: %1; color: %2;")
              .arg(darkPal.accentHex, darkPal.accentTextHex);
      QVERIFY2(submitBtn->styleSheet().contains(hoverRuleDark, Qt::CaseInsensitive),
               qPrintable(submitBtn->styleSheet()));

      hpc.displayPackageRecords(
          {{QStringLiteral("openmpi"), QStringLiteral("5.0.5"), QStringLiteral("x86_64"),
            QStringLiteral("fedora"), QStringLiteral("Installed"), QStringLiteral("Open MPI runtime")},
           {QStringLiteral("hypre"), QStringLiteral("2.31.0"), QStringLiteral("x86_64"),
            QStringLiteral("spack"), QStringLiteral("Available"), QStringLiteral("Linear solvers")}},
          QStringLiteral("$ rpm -qa\nopenmpi|5.0.5|x86_64|fedora|Installed|Open MPI runtime\n"));
      QCOMPARE(pkgTable->rowCount(), 2);
      QCOMPARE(pkgTable->item(0, 5)->foreground().color(), QColor(darkPal.textHex));
      QVERIFY(listBrowser->styleSheet().contains(darkPal.canvasHex, Qt::CaseInsensitive));
      QVERIFY(listBrowser->toHtml().contains(darkPal.textHex, Qt::CaseInsensitive));

      const QImage darkIconImg = statusCombo->itemIcon(1).pixmap(14, 14).toImage();
      tm.applyTheme(QStringLiteral("daylight_light"), false);
      hpc.reloadStyle();

      QCOMPARE(pkgTable->item(0, 5)->foreground().color(), QColor(lightPal.textHex));
      QCOMPARE(pkgTable->item(0, 0)->foreground().color(), QColor(lightPal.successHex));
      QVERIFY(listBrowser->styleSheet().contains(lightPal.canvasHex, Qt::CaseInsensitive));
      QVERIFY(listBrowser->toHtml().contains(lightPal.textHex, Qt::CaseInsensitive));
      const QImage lightIconImg = statusCombo->itemIcon(1).pixmap(14, 14).toImage();
      QVERIFY(darkIconImg != lightIconImg);
      const QString hoverRuleLight =
          QStringLiteral("QPushButton#packageSearchSubmitBtn:hover { background: %1; color: %2;")
              .arg(lightPal.accentHex, lightPal.accentTextHex);
      QVERIFY2(submitBtn->styleSheet().contains(hoverRuleLight, Qt::CaseInsensitive),
               qPrintable(submitBtn->styleSheet()));
      QVERIFY(!hpc.isSearchInProgress());
      QCOMPARE(submitBtn->text(), QStringLiteral("Search"));
    }
  }
}

