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
#include "ui/docks/FindInFilesDockWidget.hpp"
#include "ui/docks/TerminalDockWidget.hpp"
#include "ui/docks/TerminalSessionContainer.hpp"
#include "ui/style/WorkstationProxyStyle.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextLayout>
#include <QToolButton>
#include <QTreeWidget>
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
  void testAllLightThemesHaveDistinctPalettesAndContrast();
  void testFindInFilesDockWidgetRethemesCleanlyInLightModes();
  void testDisassemblyHighlighterUsesActiveThemePaletteAndContrast();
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

  // Re-applying the exact same (themeId, swatches, font) hits the cache without incrementing generation:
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

void AppearanceAndTerminalThemeTests::testAllLightThemesHaveDistinctPalettesAndContrast() {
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

  QStringList lightIds = {
      QStringLiteral("daylight_light"),     QStringLiteral("solarized_light"),
      QStringLiteral("catppuccin_latte"),   QStringLiteral("one_light"),
      QStringLiteral("bluloco_light"),      QStringLiteral("adwaita_light"),
      QStringLiteral("github_light"),       QStringLiteral("paper_nord"),
      QStringLiteral("high_contrast_light"),
  };
  for (const QString& id : tm.availableThemeIds()) {
    if (ThemeManager::isLightTheme(id) && !lightIds.contains(id)) {
      lightIds.append(id);
    }
  }

  QSet<QString> seenSignatures;
  QSet<QString> seenAccents;
  for (const QString& id : lightIds) {
    QVERIFY2(ThemeManager::isLightTheme(id), qPrintable(id + QStringLiteral(" must be light")));
    const auto pal = ThemeManager::paletteForTheme(id);
    QVERIFY2(!pal.isDark, qPrintable(id + QStringLiteral(" palette must not be dark")));
    QVERIFY2(ThemeManager::ThemePalette::wcagRelativeLuminance(QColor(pal.canvasHex)) > 0.70,
             qPrintable(id + QStringLiteral(" canvasHex must be light: ") + pal.canvasHex));
    QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(QColor(pal.textHex), QColor(pal.canvasHex)) >= 4.5,
             qPrintable(id + QStringLiteral(" textHex contrast on canvasHex too low")));
    QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(QColor(pal.textHex), QColor(pal.headerHex)) >= 4.5,
             qPrintable(id + QStringLiteral(" textHex contrast on headerHex too low")));
    QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(QColor(pal.mutedTextHex), QColor(pal.canvasHex)) >= 4.5,
             qPrintable(id + QStringLiteral(" mutedTextHex contrast on canvasHex too low")));

    const QString sig = pal.canvasHex.toLower() + QLatin1Char('|') + pal.headerHex.toLower() +
                        QLatin1Char('|') + pal.accentHex.toLower();
    QVERIFY2(!seenSignatures.contains(sig),
             qPrintable(QStringLiteral("Duplicate light theme palette signature %1 on %2").arg(sig, id)));
    seenSignatures.insert(sig);
    seenAccents.insert(pal.accentHex.toLower());

    tm.applyTheme(id, false);
    const QString qss = tm.currentStyleSheet();
    QVERIFY2(qss.contains(pal.canvasHex, Qt::CaseInsensitive), qPrintable(id + QStringLiteral(" QSS missing canvasHex")));
    QVERIFY2(qss.contains(pal.headerHex, Qt::CaseInsensitive), qPrintable(id + QStringLiteral(" QSS missing headerHex")));
    QVERIFY2(qss.contains(pal.surfaceHex, Qt::CaseInsensitive), qPrintable(id + QStringLiteral(" QSS missing surfaceHex")));
    QVERIFY2(qss.contains(pal.accentHex, Qt::CaseInsensitive), qPrintable(id + QStringLiteral(" QSS missing accentHex")));
  }
  QVERIFY2(seenAccents.size() >= 7, "Light themes must have distinct accent colors");
}

void AppearanceAndTerminalThemeTests::testFindInFilesDockWidgetRethemesCleanlyInLightModes() {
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

  // Construct while dark theme is active and widget is hidden (background tab scenario).
  gridlock::ui::FindInFilesDockWidget dock;
  QVERIFY2(dock.metaObject()->indexOfMethod("reloadStyle()") >= 0,
           "FindInFilesDockWidget::reloadStyle() must be Q_INVOKABLE");

  auto verifyLightDock = [&](const QString& themeId) {
    const auto pal = ThemeManager::paletteForTheme(themeId);
    const QString qss = dock.styleSheet();
    QVERIFY2(!qss.isEmpty(), qPrintable(themeId + QStringLiteral(" FindInFiles QSS is empty")));
    for (const QString& darkHex : {QStringLiteral("#16181d"), QStringLiteral("#21252b"),
                                   QStringLiteral("#1e1e1e"), QStringLiteral("#252526"),
                                   QStringLiteral("#141619")}) {
      QVERIFY2(!qss.contains(QStringLiteral("background-color: ") + darkHex, Qt::CaseInsensitive) &&
                   !qss.contains(QStringLiteral("background: ") + darkHex, Qt::CaseInsensitive),
               qPrintable(QStringLiteral("FindInFiles QSS retained dark bg %1 under %2").arg(darkHex, themeId)));
    }
    QVERIFY2(qss.contains(pal.canvasHex, Qt::CaseInsensitive), "Missing light canvasHex");
    QVERIFY2(qss.contains(pal.inputHex, Qt::CaseInsensitive), "Missing light inputHex");
    QVERIFY2(qss.contains(pal.surfaceHex, Qt::CaseInsensitive), "Missing light surfaceHex");
    QVERIFY2(qss.contains(pal.headerHex, Qt::CaseInsensitive), "Missing light headerHex");
    QVERIFY2(qss.contains(pal.textHex, Qt::CaseInsensitive), "Missing light textHex");
    QVERIFY2(qss.contains(pal.accentHex, Qt::CaseInsensitive), "Missing light accentHex");

    auto* queryEdit = dock.findChild<QLineEdit*>(QStringLiteral("findInFilesQueryEdit"));
    auto* statusLabel = dock.findChild<QLabel*>(QStringLiteral("findInFilesStatusLabel"));
    auto* resultsTree = dock.findChild<QTreeWidget*>(QStringLiteral("findInFilesResultsTree"));
    auto* findBtn = dock.findChild<QPushButton*>(QStringLiteral("findInFilesSearchBtn"));
    auto* caseBtn = dock.findChild<QToolButton*>(QStringLiteral("findInFilesCaseBtn"));
    QVERIFY(queryEdit && statusLabel && resultsTree && findBtn && caseBtn);

    const QColor editBg = queryEdit->palette().color(QPalette::Base);
    const QColor editFg = queryEdit->palette().color(QPalette::Text);
    QVERIFY2(ThemeManager::ThemePalette::wcagRelativeLuminance(editBg) > 0.70,
             qPrintable(themeId + QStringLiteral(" queryEdit Base is still dark: ") + editBg.name()));
    QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(editFg, editBg) >= 4.5,
             qPrintable(themeId + QStringLiteral(" queryEdit text contrast too low")));

    const QColor treeBg = resultsTree->viewport()->palette().color(QPalette::Base);
    const QColor treeFg = resultsTree->viewport()->palette().color(QPalette::Text);
    QVERIFY2(ThemeManager::ThemePalette::wcagRelativeLuminance(treeBg) > 0.70,
             qPrintable(themeId + QStringLiteral(" resultsTree Base is still dark: ") + treeBg.name()));
    QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(treeFg, treeBg) >= 4.5,
             qPrintable(themeId + QStringLiteral(" resultsTree text contrast too low")));
  };

  // Switch to Solarized Light while hidden, then show: lazy sync must retheme cleanly.
  tm.applyTheme(QStringLiteral("solarized_light"), false);
  QApplication::processEvents();
  dock.show();
  QApplication::processEvents();
  verifyLightDock(QStringLiteral("solarized_light"));

  // Switch live while visible to Catppuccin Latte: must retheme immediately.
  tm.applyTheme(QStringLiteral("catppuccin_latte"), false);
  QApplication::processEvents();
  verifyLightDock(QStringLiteral("catppuccin_latte"));
}

void AppearanceAndTerminalThemeTests::testDisassemblyHighlighterUsesActiveThemePaletteAndContrast() {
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

  gridlock::ui::DisassemblyView view;
  view.setDisassembly(QStringLiteral(
      "0x00401120 <main+0>:  endbr64                 ; MPI_Init prologue\n"
      "0x00401124 <main+4>:  push  rbp\n"
      "0x00401125 <main+5>:  mov   rbp, rsp\n"
      "0x00401128 <main+8>:  call  0x00401040\n"
      "0x0040112d <main+13>: je    0x00401178\n"
      "0x00401132 <main+18>: ret\n"));
  view.show();
  QApplication::processEvents();

  auto tokenColor = [&](const QString& needle) -> QColor {
    const QTextDocument* doc = view.document();
    if (!doc) return {};
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
      const int idx = b.text().indexOf(needle);
      if (idx < 0 || !b.layout()) continue;
      for (const QTextLayout::FormatRange& r : b.layout()->formats()) {
        if (idx >= r.start && idx < r.start + r.length && r.format.foreground().style() != Qt::NoBrush) {
          return r.format.foreground().color();
        }
      }
    }
    return {};
  };

  const QColor darkOpcode = tokenColor(QStringLiteral("endbr64"));
  const QColor darkReg = tokenColor(QStringLiteral("rbp"));
  QVERIFY2(darkOpcode.isValid(), "Dark disassembly opcode token must be highlighted");
  QVERIFY2(darkReg.isValid(), "Dark disassembly register token must be highlighted");

  const QStringList lightThemes = {
      QStringLiteral("daylight_light"), QStringLiteral("solarized_light"),
      QStringLiteral("catppuccin_latte"), QStringLiteral("one_light"),
      QStringLiteral("bluloco_light"), QStringLiteral("adwaita_light"),
      QStringLiteral("github_light"), QStringLiteral("paper_nord"),
      QStringLiteral("high_contrast_light"),
  };

  QSet<QString> distinctLightOpcodes;
  for (const QString& themeId : lightThemes) {
    tm.applyTheme(themeId, false);
    QApplication::processEvents();

    const auto pal = ThemeManager::activePalette();
    const QColor canvas(pal.canvasHex);
    QVERIFY2(!pal.isDark, qPrintable(themeId + QStringLiteral(" must be light")));

    const QStringList tokens = {QStringLiteral("endbr64"), QStringLiteral("mov"),
                                QStringLiteral("rbp"),     QStringLiteral("call"),
                                QStringLiteral("je"),      QStringLiteral("ret"),
                                QStringLiteral("0x00401120")};
    for (const QString& tok : tokens) {
      const QColor fg = tokenColor(tok);
      QVERIFY2(fg.isValid(), qPrintable(themeId + QStringLiteral(" missing format for ") + tok));
      QVERIFY2(fg.name().compare(QStringLiteral("#00ff7f"), Qt::CaseInsensitive) != 0,
               qPrintable(themeId + QStringLiteral(" leaked neon #00ff7f on ") + tok));
      QVERIFY2(fg.name().compare(QStringLiteral("#ff7f50"), Qt::CaseInsensitive) != 0,
               qPrintable(themeId + QStringLiteral(" leaked peach #ff7f50 on ") + tok));
      const double ratio = ThemeManager::ThemePalette::wcagContrastRatio(fg, canvas);
      QVERIFY2(ratio >= 4.5,
               qPrintable(QStringLiteral("%1 token '%2' color %3 on %4 contrast %.2f < 4.5")
                              .arg(themeId, tok, fg.name(), canvas.name())
                              .arg(ratio)));
    }
    distinctLightOpcodes.insert(tokenColor(QStringLiteral("endbr64")).name().toLower());
  }

  QVERIFY2(distinctLightOpcodes.size() >= 4,
           "Light themes must apply distinct per-theme opcode colors on live theme switch");
  QVERIFY2(tokenColor(QStringLiteral("endbr64")) != darkOpcode,
           "Light mode opcode color must differ from dark mode");
}

}  // namespace

QTEST_MAIN(AppearanceAndTerminalThemeTests)
#include "test_appearance_and_terminal_theme.moc"
