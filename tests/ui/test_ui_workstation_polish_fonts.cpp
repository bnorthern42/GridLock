/**
 * @file test_ui_workstation_polish_fonts.cpp
 * @brief Headless QTest coverage for unified proportional UI font scaling across all shell chrome
 *        and hiding redundant `#customDockHeader` title bars on tabified dock groups.
 */

#include "test_ui.hpp"

#include <cmath>

#include <QApplication>
#include <QColor>
#include <QDir>
#include <QDockWidget>
#include <QFileInfo>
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

  gridlock::ui::MainWindow mw;
  mw.resize(1280, 800);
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
    const QString outPath = shotsDir.filePath(fileName);
    QVERIFY(basePix.save(outPath, "PNG", 90));
    QVERIFY(QFileInfo(outPath).size() > 10000);
  }

  mw.close();
}
