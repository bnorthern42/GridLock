/**
 * @file test_preferences_icons.cpp
 * @brief Headless UI regression tests verifying PreferencesDialog renders distinct,
 *        non-duplicated icons across all category sidebar entries, sub-tabs, and buttons,
 *        with zero double-population across dark/light theme switches.
 */

#include "ScopedEnvGuard.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QCryptographicHash>
#include <QDialogButtonBox>
#include <QHash>
#include <QIcon>
#include <QImage>
#include <QListWidget>
#include <QScopeGuard>
#include <QSet>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include <functional>

namespace {

using gridlock::core::ThemeManager;
using gridlock::ui::PreferencesDialog;

// Hashes the 24x24 alpha-mask shape of a QIcon so identical glyphs are detected
// even when one item is tinted in selected accent-text color and another in text color.
QByteArray iconShapeHash(const QIcon& icon, int* opaquePixelsOut = nullptr) {
  const QImage img = icon.pixmap(QSize(24, 24)).toImage().convertToFormat(QImage::Format_ARGB32);
  QCryptographicHash hash(QCryptographicHash::Sha256);
  int nonZeroAlpha = 0;
  QByteArray alphaPlane;
  alphaPlane.reserve(img.width() * img.height());
  for (int y = 0; y < img.height(); ++y) {
    const auto* scan = reinterpret_cast<const QRgb*>(img.constScanLine(y));
    for (int x = 0; x < img.width(); ++x) {
      const unsigned char a = static_cast<unsigned char>(qAlpha(scan[x]));
      if (a > 0) ++nonZeroAlpha;
      alphaPlane.append(static_cast<char>(a));
    }
  }
  if (opaquePixelsOut) *opaquePixelsOut = nonZeroAlpha;
  hash.addData(alphaPlane);
  return hash.result().toHex();
}

bool startsWithNonAsciiSymbol(const QString& text) {
  const QString trimmed = text.trimmed();
  if (trimmed.isEmpty()) return false;
  const char16_t ch = trimmed.at(0).unicode();
  return ch > 127;
}

void collectCategoryItems(QTreeWidget* tree, QList<QTreeWidgetItem*>& out) {
  if (!tree) return;
  std::function<void(QTreeWidgetItem*)> walk = [&](QTreeWidgetItem* item) {
    if (!item) return;
    out.append(item);
    for (int c = 0; c < item->childCount(); ++c) walk(item->child(c));
  };
  for (int i = 0; i < tree->topLevelItemCount(); ++i) walk(tree->topLevelItem(i));
}

void verifyUniqueCategoryIconsAndLabels(QTreeWidget* tree, const QString& phaseLabel) {
  QVERIFY2(tree != nullptr, qPrintable(phaseLabel));
  QList<QTreeWidgetItem*> items;
  collectCategoryItems(tree, items);
  QVERIFY2(items.size() >= 14, qPrintable(QStringLiteral("%1: expected >=14 categories, got %2")
                                              .arg(phaseLabel)
                                              .arg(items.size())));

  QSet<QString> seenLabels;
  QHash<QByteArray, QString> seenIconHashes;
  for (QTreeWidgetItem* item : items) {
    const QString label = item->text(0).trimmed();
    QVERIFY2(!label.isEmpty(), qPrintable(phaseLabel));
    QVERIFY2(!seenLabels.contains(label),
             qPrintable(QStringLiteral("%1: duplicate category label '%2'").arg(phaseLabel, label)));
    seenLabels.insert(label);

    const QIcon icon = item->icon(0);
    QVERIFY2(!icon.isNull(),
             qPrintable(QStringLiteral("%1: category '%2' has null QIcon").arg(phaseLabel, label)));
    QVERIFY2(!startsWithNonAsciiSymbol(label),
             qPrintable(QStringLiteral("%1: category '%2' has QIcon plus leading non-ASCII glyph")
                            .arg(phaseLabel, label)));

    int opaquePixels = 0;
    const QByteArray shape = iconShapeHash(icon, &opaquePixels);
    QVERIFY2(opaquePixels > 0,
             qPrintable(QStringLiteral("%1: category '%2' rendered blank 24x24 icon").arg(phaseLabel, label)));
    QVERIFY2(!seenIconHashes.contains(shape),
             qPrintable(QStringLiteral("%1: category '%2' reuses the exact same icon as '%3'")
                            .arg(phaseLabel, label, seenIconHashes.value(shape))));
    seenIconHashes.insert(shape, label);
  }
}

}  // namespace

class TestPreferencesIcons : public QObject {
  Q_OBJECT

 private slots:
  void testPreferencesCategoriesAndPagesHaveZeroDuplicateIconsAcrossThemes() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& tm = ThemeManager::instance();
    const QString origTheme = tm.activeThemeId();
    const auto restoreTheme = qScopeGuard([&tm, origTheme]() {
      tm.applyTheme(origTheme.isEmpty() ? QStringLiteral("gridlock_slate") : origTheme, false);
    });

    tm.applyTheme(QStringLiteral("gridlock_slate"), false);
    QVERIFY(ThemeManager::isQtAwesomeReady());

    PreferencesDialog prefs(nullptr, /*lazyPages=*/false, /*initialPage=*/0);
    prefs.show();
    QApplication::processEvents();

    QTreeWidget* catTree = prefs.categoryTree();
    auto* mirrorList = prefs.findChild<QListWidget*>(QStringLiteral("preferencesCategoryList"));
    QVERIFY(catTree != nullptr);
    QVERIFY(mirrorList != nullptr);

    QList<QTreeWidgetItem*> initialItems;
    collectCategoryItems(catTree, initialItems);
    const int initialCount = initialItems.size();
    const int initialMirrorCount = mirrorList->count();
    QCOMPARE(initialMirrorCount, initialCount);

    // 1. Dark theme: zero duplicate category labels or icons.
    verifyUniqueCategoryIconsAndLabels(catTree, QStringLiteral("dark-initial"));

    // 2. Embedded tab widgets and buttons: no QIcon + leading non-ASCII glyph, and distinct tab icons.
    for (QTabWidget* tabs : prefs.findChildren<QTabWidget*>()) {
      QHash<QByteArray, QString> tabIconHashes;
      for (int t = 0; t < tabs->count(); ++t) {
        const QIcon tabIcon = tabs->tabIcon(t);
        const QString tabText = tabs->tabText(t);
        if (tabIcon.isNull()) continue;
        QVERIFY2(!startsWithNonAsciiSymbol(tabText),
                 qPrintable(QStringLiteral("Tab '%1' has QIcon plus leading non-ASCII glyph").arg(tabText)));
        int opaquePixels = 0;
        const QByteArray shape = iconShapeHash(tabIcon, &opaquePixels);
        QVERIFY(opaquePixels > 0);
        QVERIFY2(!tabIconHashes.contains(shape),
                 qPrintable(QStringLiteral("Tab '%1' duplicates icon of tab '%2'")
                                .arg(tabText, tabIconHashes.value(shape))));
        tabIconHashes.insert(shape, tabText);
      }
    }

    for (QAbstractButton* btn : prefs.findChildren<QAbstractButton*>()) {
      if (!btn || btn->icon().isNull()) continue;
      QVERIFY2(!startsWithNonAsciiSymbol(btn->text()),
               qPrintable(QStringLiteral("Button '%1' (%2) has QIcon plus leading non-ASCII glyph")
                              .arg(btn->text(), btn->objectName())));
    }

    if (auto* footer = prefs.findChild<QDialogButtonBox*>(QStringLiteral("preferencesFooter"))) {
      for (QAbstractButton* btn : footer->buttons()) {
        QVERIFY(btn != nullptr);
        QVERIFY2(btn->icon().isNull(),
                 qPrintable(QStringLiteral("Footer button '%1' should not render a duplicate icon")
                                .arg(btn->text())));
      }
    }

    // 3. Re-applying dark -> light -> dark preserves exact category count and distinct icons.
    for (const QString& themeId : {QStringLiteral("daylight_light"), QStringLiteral("gridlock_slate")}) {
      tm.applyTheme(themeId, false);
      QApplication::processEvents();

      QList<QTreeWidgetItem*> afterItems;
      collectCategoryItems(catTree, afterItems);
      QCOMPARE(afterItems.size(), initialCount);
      QCOMPARE(mirrorList->count(), initialMirrorCount);
      verifyUniqueCategoryIconsAndLabels(catTree, themeId);
    }
  }
};

QTEST_MAIN(TestPreferencesIcons)
#include "test_preferences_icons.moc"
