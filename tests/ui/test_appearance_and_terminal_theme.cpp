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

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QToolButton>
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
};

void AppearanceAndTerminalThemeTests::testDeferredThemeSelectionApplyAndReject() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  auto guard = qScopeGuard([prevEnv]() {
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());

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
  auto guard = qScopeGuard([prevEnv]() {
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());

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
  auto guard = qScopeGuard([prevEnv]() {
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());

  auto& tm = ThemeManager::instance();
  tm.clearInMemoryStyleCache();

  auto extractComboArrowUrl = [](const QString& qss) -> QString {
    static const QRegularExpression re(
        QStringLiteral(R"re(QComboBox::down-arrow\s*\{\s*image:\s*url\((icon:/gridlock/arrow_down_[0-9a-f]+\.svg)\))re"));
    const auto m = re.match(qss);
    return m.hasMatch() ? m.captured(1) : QString();
  };

  for (const QString& themeId :
       {QStringLiteral("gridlock_slate"), QStringLiteral("tokyo_night"),
        QStringLiteral("dracula_dark"), QStringLiteral("daylight_light")}) {
    tm.applyTheme(themeId, false);
    const QString qss = tm.currentStyleSheet();
    QVERIFY(!qss.isEmpty());
    // Must contain zero hardcoded greenish hex tokens from qt_material dark_teal or static green:
    QVERIFY2(!qss.contains(QStringLiteral("#1de9b6"), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("Found #1de9b6 in QSS for ") + themeId));
    QVERIFY2(!qss.contains(QStringLiteral("#6effe8"), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("Found #6effe8 in QSS for ") + themeId));
    QVERIFY2(!qss.contains(QStringLiteral("#10b981"), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("Found #10b981 in QSS for ") + themeId));
    QVERIFY2(!qss.contains(QStringLiteral("#00b894"), Qt::CaseInsensitive),
             qPrintable(QStringLiteral("Found #00b894 in QSS for ") + themeId));
  }

  tm.applyTheme(QStringLiteral("tokyo_night"), false);
  const QString darkArrowUrl = extractComboArrowUrl(tm.currentStyleSheet());
  QVERIFY2(!darkArrowUrl.isEmpty(), "Expected dynamic gridlock arrow SVG rule on dark theme");

  tm.applyTheme(QStringLiteral("daylight_light"), false);
  const QString lightArrowUrl = extractComboArrowUrl(tm.currentStyleSheet());
  QVERIFY2(!lightArrowUrl.isEmpty(), "Expected dynamic gridlock arrow SVG rule on light theme");
  QVERIFY2(darkArrowUrl != lightArrowUrl,
           "ComboBox/SpinBox arrow SVG must update dynamically across dark/light themes");
}

void AppearanceAndTerminalThemeTests::testTerminalDockWidgetSyncsLiveWithThemeChanged() {
  QStandardPaths::setTestModeEnabled(true);
  QTemporaryDir cfgTmp;
  QVERIFY(cfgTmp.isValid());
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  auto guard = qScopeGuard([prevEnv]() {
    if (prevEnv.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
    else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevEnv);
    ThemeManager::instance().clearInMemoryStyleCache();
  });
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgTmp.path().toUtf8());

  auto& tm = ThemeManager::instance();
  tm.clearInMemoryStyleCache();
  ConfigManager::instance().saveTerminalSettings(
      {QString(), QStringLiteral("JetBrains Mono"), 11, QString()});
  tm.applyTheme(QStringLiteral("tokyo_night"), true);

  TerminalSessionContainer container;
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

}  // namespace

QTEST_MAIN(AppearanceAndTerminalThemeTests)
#include "test_appearance_and_terminal_theme.moc"
