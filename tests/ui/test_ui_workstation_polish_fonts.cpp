/**
 * @file test_ui_workstation_polish_fonts.cpp
 * @brief Headless QTest coverage for unified proportional UI font scaling across all shell chrome
 *        and hiding redundant `#customDockHeader` title bars on tabified dock groups.
 */

#include "test_ui.hpp"
#include "ui/dialogs/project/AboutDialog.hpp"
#include "ui/style/WorkstationProxyStyle.hpp"

#include <cmath>

#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDir>
#include <QDockWidget>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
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

  auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
  mw.propagateThemeToAllWidgets();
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

  mw.hide();
}

void TestMainWindowUI::testNativeWindowChromeAndCleanMenuBarRendering() {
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
      gridlock::core::ConfigManager::instance().loadConfig();
      gridlock::core::ThemeManager::instance().applyThemeAndFonts();
    }
  } envGuard{prevTestCfg, prevTestMode};

  QStandardPaths::setTestModeEnabled(true);
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
  auto& cfg = gridlock::core::ConfigManager::instance();
  cfg.loadConfig();
  gridlock::core::ThemeManager::instance().applyThemeAndFonts();

  // 1. Fresh configuration defaults to native Qt / WM window chrome (no duplicate menu-bar controls).
  QVERIFY2(!cfg.showMenuBarWindowControls(),
           "ConfigManager::showMenuBarWindowControls() must default to false on fresh config");

  auto& mw = gridlock::tests::acquireSharedMainWindow(1280, 800);
  cfg.setShowMenuBarWindowControls(cfg.showMenuBarWindowControls());
  mw.show();
  QApplication::processEvents();

  QVERIFY2(!(mw.windowFlags() & Qt::FramelessWindowHint),
           "MainWindow must preserve native Qt / window-manager decorations");
  QVERIFY(!mw.areMenuBarWindowControlsVisible());
  QWidget* corner = mw.menuBar()->cornerWidget(Qt::TopRightCorner);
  QVERIFY2(corner == nullptr || !corner->isVisible(),
           "TopRightCorner menu-bar window controls must be absent or hidden by default");

  // 2. Opt-in menu-bar controls render crisp vector QIcons and clean tooltips, then hide cleanly when disabled.
  cfg.setShowMenuBarWindowControls(true);
  QApplication::processEvents();
  QVERIFY(mw.areMenuBarWindowControlsVisible());
  QWidget* optInCorner = mw.menuBar()->cornerWidget(Qt::TopRightCorner);
  QVERIFY2(optInCorner != nullptr && optInCorner->isVisible(),
           "Opt-in menu-bar window controls must become visible when explicitly enabled");
  auto* minBtn = mw.findChild<QToolButton*>(QStringLiteral("windowMinimizeBtn"));
  auto* maxBtn = mw.findChild<QToolButton*>(QStringLiteral("windowMaximizeBtn"));
  auto* clsBtn = mw.findChild<QToolButton*>(QStringLiteral("windowCloseBtn"));
  QVERIFY(minBtn && maxBtn && clsBtn);
  for (QToolButton* btn : {minBtn, maxBtn, clsBtn}) {
    QVERIFY2(!btn->icon().isNull(),
             qPrintable(QStringLiteral("%1 must use a crisp vector QIcon rather than text glyphs").arg(btn->objectName())));
    QVERIFY2(btn->text().trimmed().isEmpty(),
             qPrintable(QStringLiteral("%1 must not set fallback Unicode text when using a vector QIcon").arg(btn->objectName())));
  }
  QVERIFY(minBtn->toolTip().contains(QStringLiteral("Minimize"), Qt::CaseInsensitive));
  QVERIFY(maxBtn->toolTip().contains(QStringLiteral("Maximize"), Qt::CaseInsensitive));
  QVERIFY(clsBtn->toolTip().contains(QStringLiteral("Close"), Qt::CaseInsensitive));

  cfg.setShowMenuBarWindowControls(false);
  QApplication::processEvents();
  QVERIFY(!mw.areMenuBarWindowControlsVisible());
  QWidget* cornerAfter = mw.menuBar()->cornerWidget(Qt::TopRightCorner);
  QVERIFY(cornerAfter == nullptr || !cornerAfter->isVisible());

  // 3. No persistent mnemonic underscores (SH_UnderlineShortcut == 0) and zero stray single-& markers.
  QCOMPARE(qApp->style()->styleHint(QStyle::SH_UnderlineShortcut, nullptr, mw.menuBar()), 0);
  auto hasStrayMnemonicAmpersand = [](const QString& text) -> bool {
    for (int i = 0; i < text.size(); ++i) {
      if (text.at(i) == QLatin1Char('&')) {
        if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('&')) {
          ++i;  // Escaped literal ampersand ("&&") is valid.
        } else {
          return true;
        }
      }
    }
    return false;
  };
  std::function<void(QMenu*, const QString&)> auditMenuLabels = [&](QMenu* menu, const QString& path) {
    if (!menu) return;
    for (QAction* act : menu->actions()) {
      if (!act || act->isSeparator() || !act->isVisible()) continue;
      QVERIFY2(!hasStrayMnemonicAmpersand(act->text()),
               qPrintable(QStringLiteral("Stray mnemonic '&' in %1 -> '%2'").arg(path, act->text())));
      if (QMenu* sub = act->menu()) {
        auditMenuLabels(sub, path + QStringLiteral(" -> ") + act->text());
      }
    }
  };
  for (QAction* topAct : mw.menuBar()->actions()) {
    if (!topAct || !topAct->isVisible()) continue;
    QVERIFY2(!hasStrayMnemonicAmpersand(topAct->text()),
             qPrintable(QStringLiteral("Stray mnemonic '&' in top-level QMenuBar action '%1'").arg(topAct->text())));
    if (QMenu* m = topAct->menu()) {
      auditMenuLabels(m, topAct->text());
    }
  }

  // 4. Rendered dark and light menu bar + open dropdown PNG verification with WCAG AA (>= 4.5:1) contrast.
  auto relativeLuminance = [](const QColor& c) -> double {
    auto lin = [](double ch) -> double {
      return (ch <= 0.03928) ? (ch / 12.92) : std::pow((ch + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
  };
  auto contrastRatio = [&](const QColor& a, const QColor& b) -> double {
    const double l1 = relativeLuminance(a);
    const double l2 = relativeLuminance(b);
    return (std::max(l1, l2) + 0.05) / (std::min(l1, l2) + 0.05);
  };

  QDir shotsDir(QStringLiteral("docs/screenshots"));
  if (!shotsDir.exists()) shotsDir.setPath(QStringLiteral("../docs/screenshots"));
  QVERIFY(shotsDir.exists());
  QTemporaryDir tempMenuShotsDir;
  QVERIFY(tempMenuShotsDir.isValid());

  QAction* fileTopAct = nullptr;
  for (QAction* a : mw.menuBar()->actions()) {
    if (a && a->menu() && a->text().compare(QStringLiteral("File"), Qt::CaseInsensitive) == 0) {
      fileTopAct = a;
      break;
    }
  }
  QVERIFY2(fileTopAct != nullptr && fileTopAct->menu() != nullptr, "Missing top-level File menu");

  for (const auto& [themeId, fileName] : {std::make_pair(QStringLiteral("gridlock_slate"), QStringLiteral("menu_bar_dark.png")),
                                          std::make_pair(QStringLiteral("daylight_light"), QStringLiteral("menu_bar_light.png"))}) {
    gridlock::core::ThemeManager::instance().applyTheme(themeId, false);
    mw.propagateThemeToAllWidgets();
    QApplication::processEvents();

    const auto pal = gridlock::core::ThemeManager::paletteForTheme(themeId);
    const double menuContrast = contrastRatio(QColor(pal.textHex), QColor(pal.headerHex));
    QVERIFY2(menuContrast >= 4.5,
             qPrintable(QStringLiteral("Menu contrast %1 < 4.5 for theme %2").arg(menuContrast, 0, 'f', 2).arg(themeId)));

    QMenu* fileMenu = fileTopAct->menu();
    fileMenu->ensurePolished();
    fileMenu->adjustSize();
    const QRect actRect = mw.menuBar()->actionGeometry(fileTopAct);
    QVERIFY2(actRect.width() >= 20 && actRect.height() >= 18, "File menu bar geometry must be non-empty");
    QVERIFY2(fileMenu->sizeHint().width() >= 140 && fileMenu->sizeHint().height() >= 100,
             "Dropdown File QMenu must have non-empty rendered bounds");

    QPixmap basePix = mw.grab();
    QPixmap menuPix = fileMenu->grab();
    QVERIFY(!basePix.isNull() && !menuPix.isNull());
    QPainter p(&basePix);
    p.drawPixmap(QPoint(actRect.left(), actRect.bottom() + 1), menuPix);
    p.end();
    QVERIFY(gridlock::tests::saveScreenshotOrVerifyInTemp(
        basePix.toImage(), shotsDir.path(), fileName, tempMenuShotsDir.path(), 10000));
  }

  gridlock::core::ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
  mw.hide();
}

void TestMainWindowUI::testCallStackDockColumnsAndControlsFitNarrowRightSidebar() {
  gridlock::tests::releaseSharedMainWindow();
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

  auto& mw = gridlock::tests::acquireSharedMainWindow(1280, 800);
  mw.show();
  mw.setWorkspacePerspective(QStringLiteral("Debug"));
  QApplication::processEvents();

  auto* varsDock = mw.findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
  auto* callStackDock = mw.findChild<QDockWidget*>(QStringLiteral("CallStackDock"));
  auto* csWidget = mw.findChild<gridlock::ui::CallStackDockWidget*>();
  QVERIFY(varsDock != nullptr && callStackDock != nullptr && csWidget != nullptr);

  callStackDock->show();
  callStackDock->raise();
  mw.resizeDocks({varsDock}, {280}, Qt::Horizontal);
  mw.resizeDocks({callStackDock}, {280}, Qt::Horizontal);
  csWidget->resize(280, 320);
  QApplication::processEvents();

  ThreadEntry th1;
  th1.threadId = 1;
  th1.name = QStringLiteral("main");
  th1.state = QStringLiteral("stopped");
  th1.isCurrent = true;
  ThreadEntry th2;
  th2.threadId = 2;
  th2.name = QStringLiteral("omp_worker");
  th2.state = QStringLiteral("stopped");
  th2.isCurrent = false;
  csWidget->setThreads({th1, th2});

  StackFrameEntry f0;
  f0.level = 0;
  f0.function = QStringLiteral("main");
  f0.file = QStringLiteral("/workspace/tutorial/inspection_demo.cpp");
  f0.line = 13;
  f0.address = 0x004004beULL;
  StackFrameEntry f1;
  f1.level = 1;
  f1.function = QStringLiteral("__libc_start_main");
  f1.file = QStringLiteral("/lib64/libc.so.6");
  f1.line = 29;
  f1.address = 0x7ffff7c29590ULL;
  csWidget->setStackFrames({f0, f1}, 0);
  csWidget->resize(280, 320);
  QApplication::processEvents();

  // 1. Verify #, Function, Location, and Address header sections are unclipped and fit within viewport width at 280px.
  auto* table = csWidget->findChild<QTableWidget*>(QStringLiteral("callStackTable"));
  QVERIFY(table != nullptr && table->horizontalHeader() != nullptr);
  QHeaderView* hdr = table->horizontalHeader();
  QCOMPARE(table->columnCount(), 4);
  hdr->ensurePolished();
  const QFontMetrics hdrFm = hdr->fontMetrics();

  const QStringList expectedHeaders = {
      QStringLiteral("#"), QStringLiteral("Function"), QStringLiteral("Location"), QStringLiteral("Address")};
  int totalColWidth = 0;
  for (int col = 0; col < 4; ++col) {
    const QString label = table->horizontalHeaderItem(col) ? table->horizontalHeaderItem(col)->text() : expectedHeaders[col];
    QCOMPARE(label, expectedHeaders[col]);
    const int minSectionW = hdrFm.horizontalAdvance(label) + 8;
    const int secW = hdr->sectionSize(col);
    totalColWidth += secW;
    QVERIFY2(secW >= minSectionW,
             qPrintable(QStringLiteral("Column %1 ('%2') clipped at 280px: sectionSize=%3 < %4")
                            .arg(col)
                            .arg(label)
                            .arg(secW)
                            .arg(minSectionW)));
  }
  const int viewportW = table->viewport()->width();
  QVERIFY2(totalColWidth <= viewportW,
           qPrintable(QStringLiteral("CallStack columns overflow viewport at 280px: sum=%1 > viewport=%2 (col0=%3 col1=%4 col2=%5 col3=%6)")
                          .arg(totalColWidth)
                          .arg(viewportW)
                          .arg(hdr->sectionSize(0))
                          .arg(hdr->sectionSize(1))
                          .arg(hdr->sectionSize(2))
                          .arg(hdr->sectionSize(3))));

  // 2. Verify Thread selector, Single/Merged toggles, and Hide OMP fit completely inside #callStackHeaderBar / CallStackDockWidget at 280px.
  auto* hdrBar = csWidget->findChild<QWidget*>(QStringLiteral("callStackHeaderBar"));
  auto* threadCombo = csWidget->findChild<QComboBox*>(QStringLiteral("threadSelectorCombo"));
  auto* singleBtn = csWidget->findChild<QToolButton*>(QStringLiteral("callStackModeSingleBtn"));
  auto* mergedBtn = csWidget->findChild<QToolButton*>(QStringLiteral("callStackModeMergedBtn"));
  auto* ompCheck = csWidget->findChild<QCheckBox*>(QStringLiteral("callStackCollapseOmpCheck"));
  QVERIFY(hdrBar && threadCombo && singleBtn && mergedBtn && ompCheck);

  QCOMPARE(singleBtn->text(), QStringLiteral("Single"));
  QCOMPARE(mergedBtn->text(), QStringLiteral("Merged"));
  QCOMPARE(ompCheck->text(), QStringLiteral("Hide OMP"));

  // Thread selector must get generous horizontal room on its row (not crushed to ~60px "Thre").
  QVERIFY2(threadCombo->width() >= 140,
           qPrintable(QStringLiteral("#threadSelectorCombo crushed at 280px: width=%1 < 140").arg(threadCombo->width())));

  auto verifyControlsInsideBounds = [&](const QString& modeLabel) {
    for (QWidget* ctrl : hdrBar->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
      if (!ctrl || !ctrl->isVisible()) continue;
      const QRect geomInDock(ctrl->mapTo(csWidget, QPoint(0, 0)), ctrl->size());
      QVERIFY2(ctrl->geometry().left() >= 0 && ctrl->geometry().right() <= hdrBar->rect().right() &&
                   geomInDock.left() >= 0 && geomInDock.right() <= csWidget->rect().right(),
               qPrintable(QStringLiteral("[%1] Control '%2' overflows CallStackDockWidget at 280px: geom=(%3..%4) hdrRight=%5 dockRight=%6")
                              .arg(modeLabel, ctrl->objectName())
                              .arg(geomInDock.left())
                              .arg(geomInDock.right())
                              .arg(hdrBar->rect().right())
                              .arg(csWidget->rect().right())));
    }
    for (QToolButton* btn : {singleBtn, mergedBtn}) {
      const int minBtnW = btn->fontMetrics().horizontalAdvance(btn->text()) + 8;
      QVERIFY2(btn->width() >= minBtnW && btn->width() >= btn->sizeHint().width(),
               qPrintable(QStringLiteral("[%1] ToolButton '%2' clipped: w=%3 min=%4 hint=%5")
                              .arg(modeLabel, btn->text())
                              .arg(btn->width())
                              .arg(minBtnW)
                              .arg(btn->sizeHint().width())));
    }
    const int minOmpW = ompCheck->fontMetrics().horizontalAdvance(ompCheck->text()) + 20;
    QVERIFY2(ompCheck->width() >= minOmpW && ompCheck->width() >= ompCheck->sizeHint().width(),
             qPrintable(QStringLiteral("[%1] Checkbox '%2' clipped: w=%3 min=%4 hint=%5")
                            .arg(modeLabel, ompCheck->text())
                            .arg(ompCheck->width())
                            .arg(minOmpW)
                            .arg(ompCheck->sizeHint().width())));
  };

  verifyControlsInsideBounds(QStringLiteral("Single"));
  csWidget->setMergedMode(true);
  QApplication::processEvents();
  verifyControlsInsideBounds(QStringLiteral("Merged"));

  mw.hide();
}

void TestMainWindowUI::testCheckableMenuIndicatorsAndViewMenuUx() {
  QTemporaryDir tempHome;
  QVERIFY(tempHome.isValid());
  const QByteArray prevXdg = qgetenv("XDG_CONFIG_HOME");
  const QByteArray prevTestDir = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  qputenv("XDG_CONFIG_HOME", tempHome.path().toUtf8());
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", tempHome.path().toUtf8());
  QStandardPaths::setTestModeEnabled(true);
  auto restoreEnv = qScopeGuard([&]() {
    if (prevXdg.isNull()) qunsetenv("XDG_CONFIG_HOME");
    else qputenv("XDG_CONFIG_HOME", prevXdg);
    if (prevTestDir.isNull()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevTestDir);
  });

  gridlock::ui::WorkstationProxyStyle::ensureInstalled();
  QVERIFY(gridlock::ui::WorkstationProxyStyle::isInstalled());

  auto& tm = gridlock::core::ThemeManager::instance();
  const QString prevTheme = tm.activeThemeId();
  auto restoreTheme = qScopeGuard([&]() { tm.applyTheme(prevTheme, false); });

  QDir shotsDir(QStringLiteral("docs/screenshots"));
  if (!shotsDir.exists()) shotsDir.setPath(QStringLiteral("../docs/screenshots"));
  QVERIFY(shotsDir.exists());

  auto relativeLuminance = [](const QColor& c) -> double {
    auto lin = [](double v) -> double {
      return (v <= 0.03928) ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(c.redF()) + 0.7152 * lin(c.greenF()) + 0.0722 * lin(c.blueF());
  };
  auto contrastRatio = [&](const QColor& a, const QColor& b) -> double {
    const double l1 = relativeLuminance(a);
    const double l2 = relativeLuminance(b);
    return (std::max(l1, l2) + 0.05) / (std::min(l1, l2) + 0.05);
  };

  auto& mw = gridlock::tests::acquireSharedMainWindow(1600, 960);
  auto* viewMenu = mw.findChild<QMenu*>(QStringLiteral("menuView"));
  QVERIFY2(viewMenu, "Missing #menuView on MainWindow");

  auto* toolbarsMenu = viewMenu->findChild<QMenu*>(QStringLiteral("menuViewToolbars"));
  QVERIFY2(toolbarsMenu, "Missing #menuViewToolbars submenu inside #menuView");
  QVERIFY(!toolbarsMenu->actions().isEmpty());

  const auto checkTheme = [&](const QString& themeId, const QString& shotName) {
    tm.applyTheme(themeId, false);
    mw.propagateThemeToAllWidgets();
    QApplication::processEvents();

    const QString qss = qApp->styleSheet();
    // Ensure no qt_material SVG/url(...) image rule remains for QMenu::indicator so WorkstationProxyStyle paints PE_IndicatorMenuCheckMark.
    const QRegularExpression menuIndRe(QStringLiteral("QMenu::indicator[^{]*\\{[^}]*\\}"));
    auto it = menuIndRe.globalMatch(qss);
    while (it.hasNext()) {
      const QString block = it.next().captured(0);
      QVERIFY2(!block.contains(QStringLiteral("image:"), Qt::CaseInsensitive) &&
                   !block.contains(QStringLiteral("url("), Qt::CaseInsensitive),
               qPrintable(QStringLiteral("[%1] Broken qt_material url() in QMenu::indicator: %2").arg(themeId, block)));
    }

    // Verify PE_IndicatorMenuCheckMark paints distinct checked/unchecked/exclusive vector indicators.
    auto renderIndicator = [&](bool checked, bool exclusive) {
      QImage img(24, 24, QImage::Format_ARGB32_Premultiplied);
      img.fill(Qt::transparent);
      QPainter p(&img);
      QStyleOptionMenuItem opt;
      opt.rect = QRect(2, 2, 19, 19);
      opt.state = QStyle::State_Enabled | (checked ? QStyle::State_On : QStyle::State_Off);
      opt.checkType = exclusive ? QStyleOptionMenuItem::Exclusive : QStyleOptionMenuItem::NonExclusive;
      opt.checked = checked;
      qApp->style()->drawPrimitive(QStyle::PE_IndicatorMenuCheckMark, &opt, &p, viewMenu);
      p.end();
      return img;
    };

    const QImage uncheckedImg = renderIndicator(false, false);
    const QImage checkedImg = renderIndicator(true, false);
    const QImage exclusiveCheckedImg = renderIndicator(true, true);
    QVERIFY2(uncheckedImg != checkedImg,
             qPrintable(QStringLiteral("[%1] Checked and unchecked PE_IndicatorMenuCheckMark look identical").arg(themeId)));
    QVERIFY2(checkedImg != exclusiveCheckedImg,
             qPrintable(QStringLiteral("[%1] Exclusive radio and non-exclusive checkbox menu indicators look identical").arg(themeId)));

    // Verify CT_MenuItem reserves clearance for indicator + label + shortcut.
    QStyleOptionMenuItem itemOpt;
    itemOpt.initFrom(viewMenu);
    itemOpt.menuHasCheckableItems = true;
    itemOpt.checkType = QStyleOptionMenuItem::NonExclusive;
    itemOpt.checked = true;
    itemOpt.text = QStringLiteral("Toggle Disassembly Split\tCtrl+Alt+D");
    const QSize itemSz = qApp->style()->sizeFromContents(
        QStyle::CT_MenuItem, &itemOpt, QSize(180, 22), viewMenu);
    const int labelW = viewMenu->fontMetrics().horizontalAdvance(QStringLiteral("Toggle Disassembly Split"));
    const int scW = viewMenu->fontMetrics().horizontalAdvance(QStringLiteral("Ctrl+Alt+D"));
    QVERIFY2(itemSz.width() >= labelW + scW + 44,
             qPrintable(QStringLiteral("[%1] CT_MenuItem too narrow (%2 < %3)").arg(themeId).arg(itemSz.width()).arg(labelW + scW + 44)));

    // Ensure at least one checkable item is checked so we verify checked vector indicator rendering.
    if (auto* disasmAct = mw.findChild<QAction*>(QStringLiteral("view.toggle_disassembly_split"))) {
      disasmAct->setChecked(true);
    }

    // Render #menuView and verify geometry + non-empty screenshot.
    viewMenu->ensurePolished();
    viewMenu->adjustSize();
    const QSize menuSz = viewMenu->sizeHint().expandedTo(QSize(240, 120));
    viewMenu->resize(menuSz);
    viewMenu->show();
    QApplication::processEvents();

    int checkableCount = 0;
    for (QAction* act : viewMenu->actions()) {
      if (!act || act->isSeparator()) continue;
      const QRect ag = viewMenu->actionGeometry(act);
      QVERIFY2(ag.width() >= 180 && ag.height() >= 20,
               qPrintable(QStringLiteral("[%1] View menu action '%2' clipped: %3x%4")
                              .arg(themeId, act->text())
                              .arg(ag.width())
                              .arg(ag.height())));
      if (act->isCheckable()) ++checkableCount;
    }
    QVERIFY2(checkableCount >= 2, "Expected checkable actions in #menuView");

    const QPixmap shot = viewMenu->grab();
    QVERIFY(!shot.isNull() && shot.width() >= 180 && shot.height() >= 100);
    QVERIFY(gridlock::tests::saveScreenshotOrVerifyInTemp(
        shot.toImage(), shotsDir.absolutePath(), shotName, tempHome.path()));

    const auto pal = gridlock::core::ThemeManager::paletteForTheme(themeId);
    QVERIFY2(contrastRatio(QColor(pal.textHex), QColor(pal.surfaceHex)) >= 4.5,
             qPrintable(QStringLiteral("[%1] Menu text/surface contrast below 4.5:1").arg(themeId)));

    viewMenu->hide();
  };

  checkTheme(QStringLiteral("gridlock_slate"), QStringLiteral("view_menu_dark.png"));
  checkTheme(QStringLiteral("daylight_light"), QStringLiteral("view_menu_light.png"));
  gridlock::tests::releaseSharedMainWindow();
}

void TestMainWindowUI::testReleaseVersionAndAboutDialog() {
  gridlock::ui::AboutDialog dlg;
  QString combinedText = gridlock::ui::AboutDialog::buildSystemInfoMarkdown();
  for (auto* lbl : dlg.findChildren<QLabel*>()) {
    if (lbl) combinedText += QLatin1Char('\n') + lbl->text();
  }
  QVERIFY2(combinedText.contains(QStringLiteral("0.11.0")),
           "AboutDialog must display version 0.11.0");
  QVERIFY2(!combinedText.contains(QStringLiteral("0.10.0")),
           "AboutDialog must not display stale 0.10.0 version text");
}
