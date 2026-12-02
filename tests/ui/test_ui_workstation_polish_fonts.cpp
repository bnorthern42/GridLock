/**
 * @file test_ui_workstation_polish_fonts.cpp
 * @brief Headless QTest coverage for unified proportional UI font scaling across all shell chrome
 *        and hiding redundant `#customDockHeader` title bars on tabified dock groups.
 */

#include "test_ui.hpp"

#include <cmath>

#include <QApplication>
#include <QDockWidget>
#include <QMenuBar>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/docks/CallStackDockWidget.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"

void TestMainWindowUI::testUnifiedUiFontScaleAndNoDuplicateTabDockHeaders() {
  QTemporaryDir cfgDir;
  QVERIFY(cfgDir.isValid());
  const QByteArray prevTestCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const bool prevTestMode = QStandardPaths::isTestModeEnabled();
  struct EnvRestoreGuard {
    QByteArray testCfg;
    bool testMode;
    ~EnvRestoreGuard() {
      if (testCfg.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      else qputenv("GRIDLOCK_TEST_CONFIG_DIR", testCfg);
      QStandardPaths::setTestModeEnabled(testMode);
      gridlock::core::ThemeManager::instance().applyThemeAndFonts();
    }
  } envGuard{prevTestCfg, prevTestMode};

  QStandardPaths::setTestModeEnabled(true);
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
  gridlock::core::ThemeManager::instance().applyThemeAndFonts();

  gridlock::ui::MainWindow mw;
  mw.resize(1440, 900);
  auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin"));
  QVERIFY(rankSpin != nullptr);
  rankSpin->setValue(8);
  mw.setWorkspacePerspective(QStringLiteral("Debug"));
  mw.show();
  QApplication::processEvents();

  auto checkFontSizeClose = [](QWidget* widget, qreal expectedPt, const QString& label) {
    QVERIFY2(widget != nullptr, qPrintable(QStringLiteral("Missing widget: %1").arg(label)));
    widget->ensurePolished();
    const qreal actualPt = widget->font().pointSizeF();
    QVERIFY2(std::abs(actualPt - expectedPt) <= 0.5,
             qPrintable(QStringLiteral("%1 font pointSizeF=%2pt differs from expected %3pt (> 0.5pt)")
                            .arg(label).arg(actualPt, 0, 'f', 2).arg(expectedPt, 0, 'f', 2)));
  };

  auto verifyAllChromeAt = [&](qreal expectedUiPt) {
    auto* mainTb = mw.findChild<QToolBar*>(QStringLiteral("MainToolbar"));
    auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    auto* projectTree = mw.projectExplorerWidget() ? mw.projectExplorerWidget()->findChild<QTreeView*>() : nullptr;
    auto* variablesTree = mw.variablesDockWidget() ? mw.variablesDockWidget()->findChild<QTreeView*>() : nullptr;
    auto* callStackTable = mw.callStackDockWidget()
                               ? mw.callStackDockWidget()->findChild<QTableWidget*>(QStringLiteral("callStackTable"))
                               : nullptr;
    QVERIFY(mainTb && bottomTabs && bottomTabs->tabBar() && projectTree && variablesTree && callStackTable);

    checkFontSizeClose(mw.menuBar(), expectedUiPt, QStringLiteral("QMenuBar"));
    checkFontSizeClose(mainTb, expectedUiPt, QStringLiteral("#MainToolbar"));
    checkFontSizeClose(bottomTabs->tabBar(), expectedUiPt, QStringLiteral("BottomConsoleTabs QTabBar"));
    for (QTabBar* tb : mw.findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
      if (tb && tb->isVisible() && tb->count() > 0) {
        checkFontSizeClose(tb, expectedUiPt, QStringLiteral("MainWindow dock QTabBar"));
      }
    }
    checkFontSizeClose(projectTree, expectedUiPt, QStringLiteral("ProjectExplorer QTreeView"));
    checkFontSizeClose(variablesTree, expectedUiPt, QStringLiteral("VariablesDock QTreeView"));
    checkFontSizeClose(callStackTable, expectedUiPt, QStringLiteral("CallStack QTableWidget"));
    checkFontSizeClose(mw.statusBar(), expectedUiPt, QStringLiteral("QStatusBar"));
  };

  // 1. Unified default UI font scale (10pt baseline synchronized with qApp->font()).
  const qreal defaultUiPt = gridlock::core::ThemeManager::instance().uiFont().pointSizeF();
  QCOMPARE(defaultUiPt, 10.0);
  QVERIFY2(std::abs(qApp->font().pointSizeF() - defaultUiPt) <= 0.5,
           qPrintable(QStringLiteral("qApp->font() family='%1' pointSizeF=%2 pixelSize=%3 vs defaultUiPt=%4")
                          .arg(qApp->font().family())
                          .arg(qApp->font().pointSizeF(), 0, 'f', 2)
                          .arg(qApp->font().pixelSize())
                          .arg(defaultUiPt, 0, 'f', 2)));
  verifyAllChromeAt(defaultUiPt);

  // 2. Dynamic typography scaling: UI=13pt across all chrome, Code=12pt across SourceCodeView + DisassemblyView.
  const QString uiFam = gridlock::core::ThemeManager::instance().uiFont().family();
  const QString codeFam = gridlock::core::ThemeManager::instance().codeFont().family();
  mw.applyTypographySettings(uiFam, 13, codeFam, 12);
  QApplication::processEvents();
  verifyAllChromeAt(13.0);
  checkFontSizeClose(mw.sourceCodeView(), 12.0, QStringLiteral("SourceCodeView"));
  auto* disasmEdit = mw.disassemblyView() ? mw.disassemblyView()->findChild<QPlainTextEdit*>(QStringLiteral("cutterLinearDisasm")) : nullptr;
  checkFontSizeClose(disasmEdit, 12.0, QStringLiteral("DisassemblyView linear editor"));

  // Restore 10pt default before checking dock header visibility geometry.
  mw.applyTypographySettings(uiFam, 10, codeFam, 10);
  QApplication::processEvents();

  // 3. No duplicate #customDockHeader title bar in tabified dock groups.
  auto* varsDock = mw.findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
  auto* cstackDock = mw.findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
  auto* rackDock = mw.findChild<QDockWidget*>(QStringLiteral("ServerRackDock"));
  auto* explorerDock = mw.findChild<QDockWidget*>(QStringLiteral("ProjectExplorerDock"));
  QVERIFY(varsDock && cstackDock && rackDock && explorerDock);
  QWidget* varsHdr = varsDock->titleBarWidget();
  QWidget* cstackHdr = cstackDock->titleBarWidget();
  QWidget* explorerHdr = explorerDock->titleBarWidget();
  QVERIFY(varsHdr && cstackHdr && explorerHdr);

  // Upper-right (Variables | Registers | Watch) and lower-right (Call Stack | Server Rack @ ranks=8) are tabified:
  // their #customDockHeader must collapse to true 0px height with zero empty band between tab bar and dock content,
  // while standalone ProjectExplorerDock remains visible.
  QVERIFY2(!varsHdr->isVisible() || varsHdr->height() == 0,
           "Tabified VariablesDock must collapse its redundant #customDockHeader to 0px");
  QVERIFY2(!cstackHdr->isVisible() || cstackHdr->height() == 0,
           "Tabified CallStackDock (ranks=8 with ServerRack) must collapse its redundant #customDockHeader to 0px");
  QVERIFY2(explorerHdr->isVisible() && explorerHdr->height() >= 20,
           "Standalone ProjectExplorerDock must show its #customDockHeader");
  for (QTabBar* tb : mw.findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
    if (!tb || !tb->isVisible() || tb->count() < 2) continue;
    const QString firstTab = tb->tabText(0);
    QWidget* contentWidget = nullptr;
    if (firstTab.contains(QStringLiteral("Variables"), Qt::CaseInsensitive)) {
      contentWidget = mw.variablesDockWidget();
    } else if (firstTab.contains(QStringLiteral("Call Stack"), Qt::CaseInsensitive)) {
      contentWidget = mw.callStackDockWidget();
    }
    if (contentWidget && contentWidget->isVisible()) {
      const int tabBottomY = tb->mapTo(&mw, QPoint(0, tb->height())).y();
      const int contentTopY = contentWidget->mapTo(&mw, QPoint(0, 0)).y();
      const int gapPx = contentTopY - tabBottomY;
      QVERIFY2(gapPx >= -2 && gapPx <= 4,
               qPrintable(QStringLiteral("Unexpected %1px empty strip between '%2' QTabBar (bottom=%3) and dock content (top=%4)")
                              .arg(gapPx).arg(firstTab).arg(tabBottomY).arg(contentTopY)));
    }
  }

  // When ranks == 1 hides ServerRackDock, CallStackDock becomes standalone and restores its #customDockHeader.
  rankSpin->setValue(1);
  mw.syncRankCountChrome(1);
  QApplication::processEvents();
  QVERIFY2(cstackHdr->isVisible() && cstackHdr->height() >= 20,
           "Standalone CallStackDock (ranks=1) must restore its visible #customDockHeader");

  // When VariablesDock is popped out (floating), its #customDockHeader becomes visible again.
  mw.toggleDockFloating(varsDock);
  QApplication::processEvents();
  QVERIFY(mw.isDockFloating(varsDock));
  QVERIFY2(varsHdr->isVisible() && varsHdr->height() >= 20,
           "Floating VariablesDock must show its #customDockHeader with float/redock controls");

  // Redocking VariablesDock into the upper-right tab group hides its #customDockHeader again.
  mw.redockWidget(varsDock);
  QApplication::processEvents();
  QVERIFY(!mw.isDockFloating(varsDock));
  QVERIFY2(!varsHdr->isVisible() || varsHdr->height() == 0,
           "Redocked tabified VariablesDock must hide its redundant #customDockHeader again");

  mw.close();
}
