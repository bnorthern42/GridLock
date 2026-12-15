/**
 * @file test_qtawesome_icons.cpp
 * @brief Headless QtTest verifying Font Awesome 7 resource loading, HiDPI pixmap rendering,
 *        and dynamic Dark/Light theme re-tinting through ThemeManager's QIconEngine.
 */

#include <QColor>
#include <QIcon>
#include <QImage>
#include <QPixmap>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "QtAwesome.h"
#include "core/managers/ThemeManager.hpp"
#include "ui/utils/DockPanelIcons.hpp"

namespace {

QColor dominantNonTransparentColor(const QImage& img) {
  qint64 sumR = 0;
  qint64 sumG = 0;
  qint64 sumB = 0;
  qint64 totalAlpha = 0;
  for (int y = 0; y < img.height(); ++y) {
    for (int x = 0; x < img.width(); ++x) {
      const QColor px = img.pixelColor(x, y);
      if (px.alpha() > 32) {
        sumR += static_cast<qint64>(px.red()) * px.alpha();
        sumG += static_cast<qint64>(px.green()) * px.alpha();
        sumB += static_cast<qint64>(px.blue()) * px.alpha();
        totalAlpha += px.alpha();
      }
    }
  }
  if (totalAlpha == 0) return QColor();
  return QColor(static_cast<int>(sumR / totalAlpha),
                static_cast<int>(sumG / totalAlpha),
                static_cast<int>(sumB / totalAlpha));
}

int countOpaquePixels(const QImage& img) {
  int count = 0;
  for (int y = 0; y < img.height(); ++y) {
    for (int x = 0; x < img.width(); ++x) {
      if (img.pixelColor(x, y).alpha() > 32) {
        ++count;
      }
    }
  }
  return count;
}

}  // namespace

class TestQtAwesomeIcons : public QObject {
  Q_OBJECT

 private slots:
  void testFontAwesomeLoadsAndRendersHiDpi() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& tm = gridlock::core::ThemeManager::instance();
    tm.initialize();
    QVERIFY2(gridlock::core::ThemeManager::isQtAwesomeReady(),
             "Font Awesome 7 resources must initialize cleanly in standalone test binaries");

    const QIcon playIcon = gridlock::core::ThemeManager::faIcon(fa::fa_solid, fa::fa_play);
    QVERIFY(!playIcon.isNull());

    const QPixmap pm1x = playIcon.pixmap(QSize(16, 16), 1.0);
    QVERIFY(!pm1x.isNull());
    QCOMPARE(pm1x.size(), QSize(16, 16));
    QVERIFY(countOpaquePixels(pm1x.toImage()) > 10);

    const QPixmap pm2x = playIcon.pixmap(QSize(16, 16), 2.0);
    QVERIFY(!pm2x.isNull());
    QCOMPARE(pm2x.size(), QSize(32, 32));
    QCOMPARE(pm2x.devicePixelRatio(), 2.0);
    QVERIFY(countOpaquePixels(pm2x.toImage()) > 40);
  }

  void testDynamicThemeSwitchReTintsSameIconInstance() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& tm = gridlock::core::ThemeManager::instance();
    tm.setTheme(QStringLiteral("gridlock_slate"),
                gridlock::core::managers::ThemePolarity::Dark,
                gridlock::core::managers::ThemeManager::ThemePersistence::Transient);

    // Create a single QIcon instance without override color and verify it tracks theme switches.
    const QIcon roleIcon = gridlock::core::ThemeManager::iconForRole(u"step_over");
    QVERIFY(!roleIcon.isNull());

    const QImage darkImg = roleIcon.pixmap(QSize(24, 24), 1.0, QIcon::Normal, QIcon::Off).toImage();
    const QColor darkFg = dominantNonTransparentColor(darkImg);
    QVERIFY(darkFg.isValid());
    QVERIFY2(gridlock::core::ThemeManager::ThemePalette::wcagRelativeLuminance(darkFg) > 0.35,
             "Dark theme icon must render with bright foreground ink");

    tm.setTheme(QStringLiteral("daylight_light"),
                gridlock::core::managers::ThemePolarity::Light,
                gridlock::core::managers::ThemeManager::ThemePersistence::Transient);

    const QImage lightImg = roleIcon.pixmap(QSize(24, 24), 1.0, QIcon::Normal, QIcon::Off).toImage();
    const QColor lightFg = dominantNonTransparentColor(lightImg);
    QVERIFY(lightFg.isValid());
    QVERIFY2(gridlock::core::ThemeManager::ThemePalette::wcagRelativeLuminance(lightFg) < 0.25,
             "Light theme icon must re-tint dynamically to dark foreground ink");
    QVERIFY(darkFg != lightFg);

    // Disabled state must use muted disabledTextHex rather than active textHex.
    const QImage disImg = roleIcon.pixmap(QSize(24, 24), 1.0, QIcon::Disabled, QIcon::Off).toImage();
    const QColor disFg = dominantNonTransparentColor(disImg);
    QVERIFY(disFg.isValid());
    QVERIFY(disFg != lightFg);

    // Verify custom HPC SVG/vector badge and standard panel icons both render non-null.
    const QIcon rackIcon = gridlock::ui::makeDockPanelIcon(u"server_rack", QColor(Qt::white), 16);
    const QIcon termIcon = gridlock::ui::makeDockPanelIcon(u"terminal", QColor(Qt::white), 16);
    QVERIFY(!rackIcon.isNull() && countOpaquePixels(rackIcon.pixmap(16, 16).toImage()) > 10);
    QVERIFY(!termIcon.isNull() && countOpaquePixels(termIcon.pixmap(16, 16).toImage()) > 10);
  }
};

QTEST_MAIN(TestQtAwesomeIcons)
#include "test_qtawesome_icons.moc"
