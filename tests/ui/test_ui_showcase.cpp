/**
 * @file test_ui_showcase.cpp
 * @brief Regression tests and 1200x820 screenshot capture for WorkstationProxyStyle and UiShowcaseDialog.
 */

#include "test_ui.hpp"

#include <cmath>

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QRadioButton>
#include <QSet>

#include "core/managers/ThemeManager.hpp"
#include "core/utils/CliParser.hpp"
#include "ui/dialogs/project/UiShowcaseDialog.hpp"
#include "ui/dialogs/search/CommandPaletteDialog.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/style/WorkstationProxyStyle.hpp"

namespace {

int countPixelsNearColor(const QImage& img, const QRect& roi, const QColor& target, int tolerance) {
  int matches = 0;
  const QRect clipped = roi.intersected(img.rect());
  for (int y = clipped.top(); y <= clipped.bottom(); ++y) {
    for (int x = clipped.left(); x <= clipped.right(); ++x) {
      const QColor c = img.pixelColor(x, y);
      if (std::abs(c.red() - target.red()) <= tolerance &&
          std::abs(c.green() - target.green()) <= tolerance &&
          std::abs(c.blue() - target.blue()) <= tolerance) {
        ++matches;
      }
    }
  }
  return matches;
}

int countDistinctSampledColors(const QImage& img) {
  QSet<QRgb> unique;
  for (int y = 0; y < img.height(); y += 8) {
    for (int x = 0; x < img.width(); x += 8) {
      unique.insert(img.pixel(x, y));
    }
  }
  return static_cast<int>(unique.size());
}

}  // namespace

void TestMainWindowUI::testWorkstationProxyStyleAndUiShowcaseCapture() {
  auto& tm = gridlock::core::managers::ThemeManager::instance();
  const QString origTheme = tm.activeThemeId();

  // 1. Verify --ui-showcase CLI flag parsing.
  gridlock::core::utils::CliParser cli;
  QVERIFY(cli.parse({QStringLiteral("gridlock"), QStringLiteral("--ui-showcase")}));
  QVERIFY(cli.isUiShowcase());

  // 2. Verify hidden ui.control_showcase action and Command Palette discoverability.
  {
    gridlock::ui::MainWindow mw;
    auto* act = mw.findChild<QAction*>(QStringLiteral("ui.control_showcase"));
    QVERIFY(act != nullptr);
    QVERIFY(!act->isVisible());

    gridlock::ui::CommandPaletteDialog cp(&mw);
    cp.populateFromMainWindow(&mw);
    cp.openWithPrefix(QStringLiteral(">UI Control Showcase"));
    QVERIFY(cp.resultCount() > 0);
    cp.close();
  }

  // 3. Render UiShowcaseDialog at 1200x820 in GridLock Slate (Dark) and Catppuccin Latte (Light).
  const QString repoRoot = QDir(QStringLiteral("docs/screenshots")).exists()
                               ? QDir::currentPath()
                               : QFileInfo(QStringLiteral("..")).absoluteFilePath();
  const QString screenshotsDir = QDir(repoRoot).filePath(QStringLiteral("docs/screenshots"));
  QVERIFY(QDir().mkpath(screenshotsDir));

  tm.applyTheme(QStringLiteral("gridlock_slate"), false);
  QVERIFY(gridlock::ui::WorkstationProxyStyle::isInstalled());
  QCOMPARE(qApp->style()->pixelMetric(QStyle::PM_IndicatorWidth), 19);
  QCOMPARE(qApp->style()->pixelMetric(QStyle::PM_CheckBoxLabelSpacing), 8);
  QVERIFY(!qApp->styleSheet().contains(QStringLiteral("QCheckBox::indicator")));
  QVERIFY(!qApp->styleSheet().contains(QStringLiteral("QRadioButton::indicator")));

  gridlock::ui::UiShowcaseDialog dlg;
  dlg.resize(1200, 820);
  dlg.show();
  QApplication::processEvents();

  auto* cbUnchecked = dlg.findChild<QCheckBox*>(QStringLiteral("showcaseCheckUnchecked"));
  auto* cbChecked = dlg.findChild<QCheckBox*>(QStringLiteral("showcaseCheckChecked"));
  auto* rbUnselected = dlg.findChild<QRadioButton*>(QStringLiteral("showcaseRadioUnselected"));
  auto* rbSelected = dlg.findChild<QRadioButton*>(QStringLiteral("showcaseRadioSelected"));
  QVERIFY(cbUnchecked && cbChecked && rbUnselected && rbSelected);

  const QColor darkAccent(tm.activePalette().accentHex);
  const QImage darkCbOffImg = cbUnchecked->grab().toImage();
  const QImage darkCbOnImg = cbChecked->grab().toImage();
  QCOMPARE(countPixelsNearColor(darkCbOffImg, QRect(0, 0, 22, darkCbOffImg.height()), darkAccent, 24), 0);
  QVERIFY(countPixelsNearColor(darkCbOnImg, QRect(0, 0, 22, darkCbOnImg.height()), darkAccent, 32) > 40);

  const QImage darkImg = dlg.grab().toImage();
  QCOMPARE(darkImg.size(), QSize(1200, 820));
  QVERIFY(countDistinctSampledColors(darkImg) >= 24);
  QVERIFY(darkImg.pixelColor(20, 60).lightness() < 70);
  const QString darkPngPath = QDir(screenshotsDir).filePath(QStringLiteral("ui_controls_dark.png"));
  QVERIFY(darkImg.save(darkPngPath));
  QVERIFY(QFileInfo(darkPngPath).size() > 10000);

  // Switch live via showcaseThemeCombo to Catppuccin Latte (Light) and capture.
  const int latteIdx = dlg.themeCombo()->findData(QStringLiteral("catppuccin_latte"));
  QVERIFY(latteIdx >= 0);
  dlg.themeCombo()->setCurrentIndex(latteIdx);
  QApplication::processEvents();

  const QColor lightAccent(tm.activePalette().accentHex);
  const QImage lightCbOffImg = cbUnchecked->grab().toImage();
  const QImage lightCbOnImg = cbChecked->grab().toImage();
  QCOMPARE(countPixelsNearColor(lightCbOffImg, QRect(0, 0, 22, lightCbOffImg.height()), lightAccent, 24), 0);
  QVERIFY(countPixelsNearColor(lightCbOnImg, QRect(0, 0, 22, lightCbOnImg.height()), lightAccent, 32) > 40);

  const QImage lightImg = dlg.grab().toImage();
  QCOMPARE(lightImg.size(), QSize(1200, 820));
  QVERIFY(countDistinctSampledColors(lightImg) >= 24);
  QVERIFY(lightImg.pixelColor(20, 60).lightness() > 200);
  const QString lightPngPath = QDir(screenshotsDir).filePath(QStringLiteral("ui_controls_light.png"));
  QVERIFY(lightImg.save(lightPngPath));
  QVERIFY(QFileInfo(lightPngPath).size() > 10000);

  dlg.close();
  tm.applyTheme(origTheme, false);
}
