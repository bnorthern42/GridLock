/**
 * @file test_appearance_and_terminal_theme.cpp
 * @brief Headless QtTests verifying deferred Apply/OK theme application, interactive palette
 *        swatch overrides + Reset to Default, dynamic non-greenish ComboBox/SpinBox arrows,
 *        and live TerminalDockWidget theme synchronization.
 */

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeImporter.hpp"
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
using gridlock::core::managers::ThemeImporter;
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
  void testGlobalColorSchemeImporterBase16VimEmacs();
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

void AppearanceAndTerminalThemeTests::testGlobalColorSchemeImporterBase16VimEmacs() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QTemporaryDir projA;
  QTemporaryDir projB;
  QVERIFY(cfgTmp.isValid() && projA.isValid() && projB.isValid());

  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = ConfigManager::instance().workspacePath();
  auto guard = qScopeGuard([prevEnv, prevWs]() {
    ConfigManager::instance().setWorkspace(prevWs);
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeImporter::invalidateCache();
    ThemeManager::instance().clearInMemoryStyleCache();
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());
  ConfigManager::instance().setWorkspace(projA.path());
  ThemeImporter::invalidateCache();

  auto writeTempFile = [](const QString& path, const QString& content) {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write(content.toUtf8());
  };

  // 1. Base16 YAML (dark + light)
  const QString b16DarkPath = projA.path() + QStringLiteral("/oceanic_dark.yaml");
  writeTempFile(b16DarkPath, QStringLiteral(
      "scheme: \"Oceanic Dark\"\n"
      "author: \"GridLock Test\"\n"
      "base00: \"1b2b34\"\n"
      "base01: \"343d46\"\n"
      "base02: \"4f5b66\"\n"
      "base03: \"65737e\"\n"
      "base05: \"d8dee9\"\n"
      "base08: \"ec5f67\"\n"
      "base09: \"f99157\"\n"
      "base0A: \"fac863\"\n"
      "base0B: \"99c794\"\n"
      "base0C: \"5fb3b3\"\n"
      "base0D: \"6699cc\"\n"
      "base0E: \"c594c5\"\n"));

  const auto b16Dark = ThemeImporter::importFromFile(b16DarkPath);
  QVERIFY2(b16Dark.ok, qPrintable(b16Dark.error));
  QCOMPARE(b16Dark.theme.id, QStringLiteral("imported_oceanic_dark"));
  QVERIFY(b16Dark.theme.isDark);
  QVERIFY(b16Dark.savedPath.startsWith(cfgTmp.path() + QStringLiteral("/themes/")));
  QVERIFY(!QFileInfo::exists(projA.path() + QStringLiteral("/themes")));
  QVERIFY(!ThemeManager::isLightTheme(b16Dark.theme.id));
  QCOMPARE(ThemeManager::themeDisplayName(b16Dark.theme.id), QStringLiteral("Oceanic Dark"));

  const QString b16LightPath = projA.path() + QStringLiteral("/paper_mint.yml");
  writeTempFile(b16LightPath, QStringLiteral(
      "scheme: \"Paper Mint\"\n"
      "base00: \"#f7f9f8\"\n"
      "base01: \"#e9efec\"\n"
      "base02: \"#cfd9d4\"\n"
      "base05: \"#24302b\"\n"
      "base0D: \"#0f766e\"\n"));

  const auto b16Light = ThemeImporter::importFromFile(b16LightPath);
  QVERIFY2(b16Light.ok, qPrintable(b16Light.error));
  QVERIFY(!b16Light.theme.isDark);
  QVERIFY(ThemeManager::isLightTheme(b16Light.theme.id));

  // 2. Vim colorscheme (.vim) with low-contrast Normal text & unmapped group reporting
  const QString vimPath = projA.path() + QStringLiteral("/nordic_test.vim");
  writeTempFile(vimPath, QStringLiteral(
      "\" Test Vim colorscheme\n"
      "let g:colors_name = 'Nordic Test'\n"
      "hi Normal guibg=#1e222a guifg=#303642\n"
      "hi StatusLine guibg=#282e38 guifg=#88c0d0\n"
      "hi Comment guifg=#616e88 guibg=NONE\n"
      "hi Keyword guifg=#81a1c1\n"
      "hi Function guifg=#88c0d0\n"
      "hi String guifg=#a3be8c\n"
      "hi Visual guibg=#3b4252\n"
      "hi ErrorMsg guifg=#bf616a\n"
      "hi CustomUnmappedGroup guifg=#ebcb8b\n"));

  const auto vimRes = ThemeImporter::importFromFile(vimPath);
  QVERIFY2(vimRes.ok, qPrintable(vimRes.error));
  QCOMPARE(vimRes.theme.id, QStringLiteral("imported_nordic_test"));
  QVERIFY(vimRes.theme.isDark);
  QVERIFY(vimRes.unmappedGroups.contains(QStringLiteral("CustomUnmappedGroup")));
  const auto vimPal = ThemeManager::paletteForTheme(vimRes.theme.id);
  QVERIFY2(ThemeManager::ThemePalette::wcagContrastRatio(QColor(vimPal.textHex),
                                                         QColor(vimPal.canvasHex)) >= 4.5,
           "Imported Vim text color must be contrast-normalized to >= 4.5");

  // 3. Emacs *-theme.el with (let ...) variable substitution
  const QString elPath = projA.path() + QStringLiteral("/midnight-spark-theme.el");
  writeTempFile(elPath, QStringLiteral(
      "(deftheme midnight-spark \"Test Emacs theme\")\n"
      "(let ((bg \"#151722\")\n"
      "      (fg \"#e4e8f5\")\n"
      "      (bar \"#1f2335\")\n"
      "      (acc \"#7aa2f7\")\n"
      "      (kw \"#bb9af7\")\n"
      "      (str \"#9ece6a\")\n"
      "      (sel \"#33467c\"))\n"
      "  (custom-theme-set-faces\n"
      "   'midnight-spark\n"
      "   `(default ((t (:foreground ,fg :background ,bg))))\n"
      "   `(mode-line ((t (:background ,bar :foreground ,acc))))\n"
      "   `(region ((t (:background ,sel))))\n"
      "   `(font-lock-keyword-face ((t (:foreground ,kw))))\n"
      "   `(font-lock-string-face ((t (:foreground ,str))))\n"
      "   `(font-lock-function-name-face ((t (:foreground ,acc))))\n"
      "   `(org-level-1 ((t (:foreground ,acc))))))\n"));

  const auto elRes = ThemeImporter::importFromFile(elPath);
  QVERIFY2(elRes.ok, qPrintable(elRes.error));
  QCOMPARE(elRes.theme.id, QStringLiteral("imported_midnight_spark"));
  QCOMPARE(elRes.theme.swatches.value(0), QStringLiteral("#151722"));
  QCOMPARE(elRes.theme.swatches.value(3), QStringLiteral("#7aa2f7"));
  QCOMPARE(elRes.theme.syntax.keyword, QStringLiteral("#bb9af7"));
  QCOMPARE(elRes.theme.syntax.stringLit, QStringLiteral("#9ece6a"));
  QVERIFY(elRes.unmappedGroups.contains(QStringLiteral("org-level-1")));

  // 4. Global persistence across cache reset and different project workspace
  ThemeImporter::invalidateCache();
  ConfigManager::instance().setWorkspace(projB.path());
  const QStringList globalIds = ThemeManager::instance().availableThemeIds();
  QVERIFY(globalIds.contains(b16Dark.theme.id));
  QVERIFY(globalIds.contains(b16Light.theme.id));
  QVERIFY(globalIds.contains(vimRes.theme.id));
  QVERIFY(globalIds.contains(elRes.theme.id));

  // Apply imported theme live without restart
  ThemeManager::instance().applyTheme(elRes.theme.id, false);
  QCOMPARE(ThemeManager::instance().activeThemeId(), elRes.theme.id);
  QCOMPARE(ThemeManager::activePalette().canvasHex, QStringLiteral("#151722"));

  // 5. Preferences -> Appearance UI import & remove flow
  AppearanceSettingsPage page;
  QVERIFY(page.importThemeButton() != nullptr);
  QVERIFY(page.removeThemeButton() != nullptr);
  QVERIFY(page.removeThemeButton()->isEnabled());  // currently active theme is imported
  QVERIFY(page.removeSelectedImportedTheme());
  QVERIFY(!ThemeManager::instance().availableThemeIds().contains(elRes.theme.id));
  QCOMPARE(page.selectedTheme(), QStringLiteral("gridlock_slate"));
  QVERIFY(!page.removeThemeButton()->isEnabled());  // built-in theme cannot be removed

  // 6. Malformed input handling
  const QString badPath = projA.path() + QStringLiteral("/broken.yaml");
  writeTempFile(badPath, QStringLiteral("not_a_base16_file: true\nfoo: bar\n"));
  QVERIFY(!page.importThemeFile(badPath, /*showMessageOnError=*/false));
  QVERIFY(!ThemeImporter::parseVimColorScheme(QStringLiteral("\" comment only\n"), QStringLiteral("x")).ok);
  QVERIFY(!ThemeImporter::parseEmacsTheme(QStringLiteral("(message \"no faces\")"), QStringLiteral("x")).ok);
}

}  // namespace

QTEST_MAIN(AppearanceAndTerminalThemeTests)
#include "test_appearance_and_terminal_theme.moc"
