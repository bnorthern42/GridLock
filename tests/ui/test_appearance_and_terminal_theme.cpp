/**
 * @file test_appearance_and_terminal_theme.cpp
 * @brief Headless QtTests verifying deferred Apply/OK theme application, interactive palette
 *        swatch overrides + Reset to Default, dynamic non-greenish ComboBox/SpinBox arrows,
 *        and live TerminalDockWidget theme synchronization.
 */

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/dialogs/preferences/AppearanceSettingsPage.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/docks/TerminalDockWidget.hpp"
#include "ui/docks/TerminalSessionContainer.hpp"
#include "ui/style/WorkstationProxyStyle.hpp"

#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QImage>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

using gridlock::core::ConfigManager;
using gridlock::core::managers::ThemeManager;
using gridlock::ui::AppearanceSettingsPage;
using gridlock::ui::PreferencesDialog;
using gridlock::ui::TerminalDockWidget;
using gridlock::ui::TerminalSessionContainer;

class AppearanceAndTerminalThemeTests : public QObject {
  Q_OBJECT

 private slots:
  void testDeferredThemeSelectionApplyAndReject();
  void testPaletteSwatchOverridesAndResetToDefault();
  void testComboAndSpinBoxArrowsHaveNoHardcodedGreenAndFollowTheme();
  void testTerminalDockWidgetSyncsLiveWithThemeChanged();
  void testLazyThemeSyncAndQssCacheHit();
  void testComboBoxHasNoCenterAccentTriangle();
  void testLazyPreferencesDialogMaterializesPagesOnDemand();
};

void AppearanceAndTerminalThemeTests::testDeferredThemeSelectionApplyAndReject() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(cfgTmp.path());

  auto& tm = ThemeManager::instance();
  tm.clearInMemoryStyleCache();
  tm.applyTheme(QStringLiteral("gridlock_slate"), true);
  QCOMPARE(tm.activeThemeId(), QStringLiteral("gridlock_slate"));
  const QString initialQss = qApp->styleSheet();

  PreferencesDialog dlg;
  auto* appPage = dlg.findChild<AppearanceSettingsPage*>();
  auto* themeCombo = dlg.findChild<QComboBox*>(QStringLiteral("themeSelectorCombo"));
  QVERIFY(appPage != nullptr);
  QVERIFY(themeCombo != nullptr);

  QSignalSpy themeChangedSpy(&tm, &ThemeManager::themeChanged);

  // Selecting Tokyo Night in the dropdown must NOT apply or mutate ThemeManager / qApp QSS:
  const int tokyoIdx = themeCombo->findData(QStringLiteral("tokyo_night"));
  QVERIFY(tokyoIdx >= 0);
  themeCombo->setCurrentIndex(tokyoIdx);
  QApplication::processEvents();

  QCOMPARE(appPage->selectedTheme(), QStringLiteral("tokyo_night"));
  QCOMPARE(tm.activeThemeId(), QStringLiteral("gridlock_slate"));
  QCOMPARE(themeChangedSpy.count(), 0);
  QCOMPARE(qApp->styleSheet(), initialQss);

  // Cancelling (`reject()`) discards staged theme selection and leaves active theme untouched:
  dlg.reject();
  QApplication::processEvents();
  QCOMPARE(tm.activeThemeId(), QStringLiteral("gridlock_slate"));
  QCOMPARE(themeChangedSpy.count(), 0);

  // Re-selecting Tokyo Night and clicking Apply commits and applies the theme:
  themeCombo->setCurrentIndex(tokyoIdx);
  QCOMPARE(tm.activeThemeId(), QStringLiteral("gridlock_slate"));
  dlg.apply();
  QApplication::processEvents();
  QCOMPARE(tm.activeThemeId(), QStringLiteral("tokyo_night"));
  QVERIFY(themeChangedSpy.count() >= 1);

  // Browsing another theme after Apply and hitting reject() keeps Tokyo Night active:
  const int nordIdx = themeCombo->findData(QStringLiteral("nord_dark"));
  QVERIFY(nordIdx >= 0);
  themeCombo->setCurrentIndex(nordIdx);
  QCOMPARE(tm.activeThemeId(), QStringLiteral("tokyo_night"));
  dlg.reject();
  QCOMPARE(tm.activeThemeId(), QStringLiteral("tokyo_night"));
}

void AppearanceAndTerminalThemeTests::testPaletteSwatchOverridesAndResetToDefault() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(cfgTmp.path());

  auto& tm = ThemeManager::instance();
  tm.clearInMemoryStyleCache();
  tm.applyTheme(QStringLiteral("tokyo_night"), true);

  const QStringList baseDefaults =
      ThemeManager::defaultThemeSwatchColors(QStringLiteral("tokyo_night"));
  QCOMPARE(baseDefaults.size(), 5);

  PreferencesDialog dlg;
  auto* appPage = dlg.findChild<AppearanceSettingsPage*>();
  QVERIFY(appPage != nullptr);
  QCOMPARE(appPage->swatchButtons().size(), 5);
  QVERIFY(appPage->resetSwatchesButton() != nullptr);
  QVERIFY(!appPage->resetSwatchesButton()->isEnabled());

  // Stage custom Canvas (#101420) and Accent (#ff6b35) overrides:
  appPage->setStagedSwatchColor(0, QColor(QStringLiteral("#101420")));
  appPage->setStagedSwatchColor(3, QColor(QStringLiteral("#ff6b35")));
  QVERIFY(appPage->hasCustomStagedSwatches());
  QVERIFY(appPage->resetSwatchesButton()->isEnabled());

  // Before Apply, ThemeManager still reports unmodified base defaults:
  QCOMPARE(ThemeManager::themeSwatchColors(QStringLiteral("tokyo_night")), baseDefaults);

  // Apply commits custom swatch overrides into ConfigManager & ThemeManager:
  dlg.apply();
  QApplication::processEvents();
  const QStringList appliedSwatches =
      ThemeManager::themeSwatchColors(QStringLiteral("tokyo_night"));
  QCOMPARE(appliedSwatches[0], QStringLiteral("#101420"));
  QCOMPARE(appliedSwatches[3], QStringLiteral("#ff6b35"));
  QCOMPARE(ThemeManager::activePalette().canvasHex.toLower(), QStringLiteral("#101420"));
  QCOMPARE(ThemeManager::activePalette().accentHex.toLower(), QStringLiteral("#ff6b35"));
  QVERIFY(qApp->styleSheet().contains(QStringLiteral("#ff6b35"), Qt::CaseInsensitive));

  // Clicking Reset to Default stages the exact built-in colors and Apply restores them:
  QVERIFY(appPage->resetSwatchesButton()->isEnabled());
  appPage->resetSwatchesButton()->click();
  QVERIFY(!appPage->hasCustomStagedSwatches());
  QVERIFY(!appPage->resetSwatchesButton()->isEnabled());
  dlg.apply();
  QApplication::processEvents();

  QCOMPARE(ThemeManager::themeSwatchColors(QStringLiteral("tokyo_night")), baseDefaults);
  QVERIFY(!ConfigManager::instance().hasCustomThemeSwatchOverrides(QStringLiteral("tokyo_night")));
}

void AppearanceAndTerminalThemeTests::testComboAndSpinBoxArrowsHaveNoHardcodedGreenAndFollowTheme() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(cfgTmp.path());

  auto& tm = ThemeManager::instance();
  tm.clearInMemoryStyleCache();

  auto readSvg = [&](const QString& relPath) -> QString {
    const QString fullPath =
        ConfigManager::configDirectory() + QStringLiteral("/acss/qt_material/") + relPath;
    QFile f(fullPath);
    if (!f.open(QIODevice::ReadOnly)) return QString();
    return QString::fromUtf8(f.readAll());
  };

  for (const QString& themeId :
       {QStringLiteral("gridlock_slate"), QStringLiteral("tokyo_night"),
        QStringLiteral("dracula"), QStringLiteral("daylight_light")}) {
    tm.applyTheme(themeId, false);
    const QString qss = tm.currentStyleSheet();
    QVERIFY(!qss.isEmpty());
    // Must contain zero hardcoded greenish hex tokens from qt_material dark_teal or static green:
    for (const QString& badHex : {QStringLiteral("#1de9b6"), QStringLiteral("#6effe8"),
                                  QStringLiteral("#10b981"), QStringLiteral("#00b894")}) {
      QVERIFY2(!qss.contains(badHex, Qt::CaseInsensitive),
               qPrintable(QStringLiteral("Found %1 in QSS for %2").arg(badHex, themeId)));
    }
    // Must contain zero centered overlay chevron QSS overrides:
    QVERIFY2(!qss.contains(QStringLiteral("icon:/gridlock/arrow_"), Qt::CaseInsensitive),
             "Centered gridlock/arrow_ QSS override must be removed");
    QVERIFY2(!qss.contains(QRegularExpression(
                 QStringLiteral(R"re(QSpinBox::(?:up|down)-arrow\s*\{[^}]*image:)re"))),
             "QSpinBox::up-arrow / down-arrow image: override must not exist");

    // Generated SVG files must also have zero #1de9b6 / #6effe8 / #10b981 / #00b894:
    for (const QString& svgRel : {QStringLiteral("primary/downarrow.svg"),
                                  QStringLiteral("primary/uparrow.svg"),
                                  QStringLiteral("accent/downarrow.svg"),
                                  QStringLiteral("accent/uparrow.svg"),
                                  QStringLiteral("disabled/downarrow.svg"),
                                  QStringLiteral("disabled/uparrow.svg")}) {
      const QString svg = readSvg(svgRel);
      QVERIFY2(!svg.isEmpty(), qPrintable(QStringLiteral("Missing SVG: ") + svgRel));
      for (const QString& badHex : {QStringLiteral("#1de9b6"), QStringLiteral("#6effe8"),
                                    QStringLiteral("#10b981"), QStringLiteral("#00b894")}) {
        QVERIFY2(!svg.contains(badHex, Qt::CaseInsensitive),
                 qPrintable(QStringLiteral("Found %1 in %2 for %3").arg(badHex, svgRel, themeId)));
      }
    }
  }

  tm.applyTheme(QStringLiteral("tokyo_night"), false);
  const auto darkPal = ThemeManager::paletteForTheme(QStringLiteral("tokyo_night"));
  QVERIFY(readSvg(QStringLiteral("primary/downarrow.svg"))
              .contains(darkPal.mutedTextHex, Qt::CaseInsensitive));
  QVERIFY(readSvg(QStringLiteral("accent/downarrow.svg"))
              .contains(darkPal.accentHex, Qt::CaseInsensitive));
  QVERIFY(readSvg(QStringLiteral("disabled/downarrow.svg"))
              .contains(darkPal.disabledTextHex, Qt::CaseInsensitive));

  tm.applyTheme(QStringLiteral("daylight_light"), false);
  const auto lightPal = ThemeManager::paletteForTheme(QStringLiteral("daylight_light"));
  QVERIFY(readSvg(QStringLiteral("primary/downarrow.svg"))
              .contains(lightPal.mutedTextHex, Qt::CaseInsensitive));
  QVERIFY(readSvg(QStringLiteral("accent/downarrow.svg"))
              .contains(lightPal.accentHex, Qt::CaseInsensitive));
  QVERIFY(readSvg(QStringLiteral("disabled/downarrow.svg"))
              .contains(lightPal.disabledTextHex, Qt::CaseInsensitive));
}

void AppearanceAndTerminalThemeTests::testTerminalDockWidgetSyncsLiveWithThemeChanged() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(cfgTmp.path());

  auto& tm = ThemeManager::instance();
  tm.clearInMemoryStyleCache();
  ConfigManager::instance().saveTerminalSettings(
      {QString(), QStringLiteral("JetBrains Mono"), 11, QString()});
  tm.applyTheme(QStringLiteral("tokyo_night"), true);

  TerminalSessionContainer container;
  container.show();
  QApplication::processEvents();
  TerminalDockWidget* term = container.activeTerminal();
  QVERIFY(term != nullptr);

  const auto tokyoPal = ThemeManager::paletteForTheme(QStringLiteral("tokyo_night"));
  QCOMPARE(term->activeBackgroundColor().name().toLower(), tokyoPal.canvasHex.toLower());
  QCOMPARE(term->activeForegroundColor().name().toLower(), tokyoPal.textHex.toLower());
  QCOMPARE(term->activeCursorColor().name().toLower(), tokyoPal.accentHex.toLower());
  QCOMPARE(term->activeAnsiPalette().size(), 16);

  // Switching to Daylight Light emits `themeChanged` and updates the open terminal immediately:
  tm.applyTheme(QStringLiteral("daylight_light"), true);
  QApplication::processEvents();

  const auto lightPal = ThemeManager::paletteForTheme(QStringLiteral("daylight_light"));
  QCOMPARE(term->activeBackgroundColor().name().toLower(), lightPal.canvasHex.toLower());
  QCOMPARE(term->activeForegroundColor().name().toLower(), lightPal.textHex.toLower());
  QCOMPARE(term->activeCursorColor().name().toLower(), lightPal.accentHex.toLower());

  // Customizing Canvas + Accent swatch overrides on Nord Dark also propagates live to open terminals:
  ConfigManager::instance().setCustomThemeSwatchOverrides(
      QStringLiteral("nord_dark"),
      {QStringLiteral("#142230"), QString(), QString(), QStringLiteral("#ff8800"), QString()});
  tm.applyTheme(QStringLiteral("nord_dark"), true);
  QApplication::processEvents();

  QCOMPARE(term->activeBackgroundColor().name().toLower(), QStringLiteral("#142230"));
  QCOMPARE(term->activeCursorColor().name().toLower(), QStringLiteral("#ff8800"));
}

void AppearanceAndTerminalThemeTests::testLazyThemeSyncAndQssCacheHit() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(cfgTmp.path());

  auto& tm = ThemeManager::instance();
  tm.clearInMemoryStyleCache();
  tm.applyTheme(QStringLiteral("gridlock_slate"), false);

  QWidget visibleWidget;
  visibleWidget.show();
  QWidget hiddenWidget;
  QVERIFY(!hiddenWidget.isVisible());

  int visibleSyncCount = 0;
  int hiddenSyncCount = 0;
  QObject::connect(&tm, &ThemeManager::themeChanged, &visibleWidget, [&](const QString&) {
    ThemeManager::syncOrDeferTheme(&visibleWidget, [&]() { ++visibleSyncCount; });
  });
  QObject::connect(&tm, &ThemeManager::themeChanged, &hiddenWidget, [&](const QString&) {
    ThemeManager::syncOrDeferTheme(&hiddenWidget, [&]() { ++hiddenSyncCount; });
  });

  const uint64_t genBefore = tm.themeGeneration();
  tm.applyTheme(QStringLiteral("tokyo_night"), false);
  QApplication::processEvents();

  // Visible widget synced immediately; hidden widget remains dirty at prior generation until shown:
  QVERIFY(tm.themeGeneration() > genBefore);
  QCOMPARE(visibleSyncCount, 1);
  QVERIFY(!ThemeManager::needsThemeSync(&visibleWidget));
  QCOMPARE(hiddenSyncCount, 0);
  QVERIFY(ThemeManager::needsThemeSync(&hiddenWidget));

  // Showing the hidden widget triggers LazyThemeSyncFilter on demand:
  hiddenWidget.show();
  QApplication::processEvents();
  QCOMPARE(hiddenSyncCount, 1);
  QVERIFY(!ThemeManager::needsThemeSync(&hiddenWidget));

  // Re-applying the exact same (themeId, swatches, font) is a no-op without incrementing generation
  // (on-disk QSS cache hit/mtime/stale-overwrite checks are consolidated in test_theme_icon_search_path.cpp):
  const uint64_t genAfter = tm.themeGeneration();
  QSignalSpy themeChangedSpy(&tm, &ThemeManager::themeChanged);
  tm.applyTheme(QStringLiteral("tokyo_night"), false);
  QApplication::processEvents();
  QCOMPARE(tm.themeGeneration(), genAfter);
  QCOMPARE(themeChangedSpy.count(), 0);
  QCOMPARE(visibleSyncCount, 1);
  QCOMPARE(hiddenSyncCount, 1);
}

void AppearanceAndTerminalThemeTests::testComboBoxHasNoCenterAccentTriangle() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(cfgTmp.path());

  gridlock::ui::WorkstationProxyStyle::ensureInstalled();
  auto& tm = ThemeManager::instance();
  tm.clearInMemoryStyleCache();
  tm.applyTheme(QStringLiteral("bluloco_dark"), false);
  qApp->setStyleSheet(tm.currentStyleSheet());
  QApplication::processEvents();

  // Exercise a live PreferencesDialog (Appearance page) so both qApp QSS and PreferencesDialogChrome
  // are active simultaneously, testing both unfocused and focused QComboBox instances.
  PreferencesDialog dlg;
  dlg.resize(960, 680);
  dlg.show();
  QApplication::processEvents();

  auto* appearance = dlg.findChild<AppearanceSettingsPage*>();
  QVERIFY(appearance != nullptr);
  const auto combos = appearance->findChildren<QComboBox*>();
  QVERIFY2(combos.size() >= 2, "AppearanceSettingsPage must contain multiple QComboBox controls");

  // Give focus to a different widget so every inspected QComboBox is unfocused (matching live bug),
  // then also verify a focused QComboBox.
  QPushButton* focusSink = dlg.findChild<QPushButton*>();
  if (focusSink) focusSink->setFocus();
  QApplication::processEvents();

  auto inspectCombo = [&](QComboBox* combo, const char* label) {
    QVERIFY(combo != nullptr);
    const QImage img = combo->grab().toImage().convertToFormat(QImage::Format_ARGB32);
    QVERIFY(!img.isNull());
    const int x0 = (img.width() * 35) / 100;
    const int x1 = (img.width() * 65) / 100;
    const int y0 = (img.height() * 20) / 100;
    const int y1 = (img.height() * 80) / 100;
    int accentBluePixels = 0;
    for (int y = y0; y < y1; ++y) {
      for (int x = x0; x < x1; ++x) {
        const QColor c = img.pixelColor(x, y);
        if (c.blue() > c.red() + 40 && c.blue() > c.green() + 20) {
          ++accentBluePixels;
        }
      }
    }
    QVERIFY2(accentBluePixels == 0,
             qPrintable(QStringLiteral("%1 had %2 accent-blue pixels in center band")
                            .arg(QLatin1String(label))
                            .arg(accentBluePixels)));

    // Verify the single right-aligned dropdown arrow is still rendered in the rightmost 28 px.
    const QColor bgRef = img.pixelColor(img.width() - 2, img.height() / 2);
    int rightArrowPixels = 0;
    const int rx0 = (std::max)(0, img.width() - 28);
    const int rx1 = (std::max)(rx0, img.width() - 2);
    for (int y = y0; y < y1; ++y) {
      for (int x = rx0; x < rx1; ++x) {
        const QColor c = img.pixelColor(x, y);
        const int diff = std::abs(c.red() - bgRef.red()) +
                         std::abs(c.green() - bgRef.green()) +
                         std::abs(c.blue() - bgRef.blue());
        if (diff > 45) ++rightArrowPixels;
      }
    }
    QVERIFY2(rightArrowPixels > 0,
             qPrintable(QStringLiteral("%1 is missing its right-aligned dropdown arrow")
                            .arg(QLatin1String(label))));
  };

  inspectCombo(combos[0], "unfocused theme QComboBox");
  inspectCombo(combos[1], "unfocused secondary QComboBox");
  combos[0]->setFocus();
  QApplication::processEvents();
  inspectCombo(combos[0], "focused theme QComboBox");
}

void AppearanceAndTerminalThemeTests::testLazyPreferencesDialogMaterializesPagesOnDemand() {
  PreferencesDialog dlg(nullptr, true, 0);
  QVERIFY(dlg.findChild<AppearanceSettingsPage*>() != nullptr);
  QVERIFY(dlg.findChild<gridlock::ui::SnippetSettingsPage*>() == nullptr);
  QVERIFY(dlg.findChild<gridlock::ui::PluginSettingsPage*>() == nullptr);
  QVERIFY(dlg.findChild<gridlock::ui::KeybindingsSettingsPage*>() == nullptr);

  // Applying while other pages are unvisited must succeed cleanly without constructing them.
  dlg.apply();
  QVERIFY(dlg.findChild<gridlock::ui::SnippetSettingsPage*>() == nullptr);
  QVERIFY(dlg.findChild<gridlock::ui::PluginSettingsPage*>() == nullptr);

  // Selecting Snippets materializes only that page on demand.
  dlg.selectCategoryPage(12);
  QVERIFY(dlg.findChild<gridlock::ui::SnippetSettingsPage*>() != nullptr);
  QVERIFY(dlg.findChild<gridlock::ui::PluginSettingsPage*>() == nullptr);
}

}  // namespace

QTEST_MAIN(AppearanceAndTerminalThemeTests)
#include "test_appearance_and_terminal_theme.moc"
