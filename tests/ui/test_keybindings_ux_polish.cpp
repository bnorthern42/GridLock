/**
 * @file test_keybindings_ux_polish.cpp
 * @brief Headless UI regression tests verifying simplified Keybindings Preferences UX:
 *        unified sidebar/page heading, collapsed Advanced Key Options with renamed
 *        Key-Chord Popup Delay, honest button/context-menu enable states, Reset All confirmation,
 *        font-scaled unclipped row heights at 10pt/14pt, assigned-first category sorting, and
 *        Press Key to Find Alt+B capture suppression.
 */

#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include <memory>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ShortcutManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/preferences/KeyCaptureDialog.hpp"
#include "ui/dialogs/preferences/KeybindingsSettingsPage.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/style/WorkstationProxyStyle.hpp"

using gridlock::core::ConfigManager;
using gridlock::core::ShortcutManager;
using gridlock::core::ThemeManager;
using gridlock::ui::KeyCaptureDialog;
using gridlock::ui::KeybindingsSettingsPage;
using gridlock::ui::MainWindow;
using gridlock::ui::PreferencesDialog;
using gridlock::ui::WorkstationProxyStyle;
using gridlock::ui_test::ScopedEnvGuard;

namespace {

void maybeDumpWidget(QWidget* w, const QString& tag) {
  const QByteArray prefix = qgetenv("GRIDLOCK_729_DUMP_PREFIX");
  if (prefix.isEmpty() || !w) return;
  const QString path = QString::fromUtf8(prefix) + QLatin1Char('_') + tag + QStringLiteral(".png");
  w->grab().save(path);
}

QString stripHtmlTags(QString s) {
  static const QRegularExpression kTagRe(QStringLiteral("<[^>]*>"));
  return s.remove(kTagRe).trimmed();
}

}  // namespace

class TestKeybindingsUxPolish : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase() {
    m_tmpDir = std::make_unique<QTemporaryDir>();
    QVERIFY(m_tmpDir->isValid());
    const QByteArray cfgPath = m_tmpDir->filePath(QStringLiteral("cfg")).toUtf8();
    const QByteArray statePath = m_tmpDir->filePath(QStringLiteral("state")).toUtf8();
    const QByteArray cachePath = m_tmpDir->filePath(QStringLiteral("cache")).toUtf8();
    m_cfgGuard = std::make_unique<ScopedEnvGuard>("GRIDLOCK_TEST_CONFIG_DIR", cfgPath);
    m_xdgCfgGuard = std::make_unique<ScopedEnvGuard>("XDG_CONFIG_HOME", cfgPath);
    m_xdgStateGuard = std::make_unique<ScopedEnvGuard>("XDG_STATE_HOME", statePath);
    m_xdgCacheGuard = std::make_unique<ScopedEnvGuard>("XDG_CACHE_HOME", cachePath);
    WorkstationProxyStyle::ensureInstalled();
    QVERIFY(ConfigManager::instance().configFilePath().startsWith(m_tmpDir->path()));
  }

  void cleanup() {
    auto& sm = ShortcutManager::instance();
    sm.resetAllToDefaults(true);
    auto& cfg = ConfigManager::instance();
    cfg.setLeaderKeyNotation(QStringLiteral("Space"));
    cfg.setWhatKeyDelayMs(350);
    QSettings s(ConfigManager::debuggerSettingsPath(), QSettings::IniFormat);
    s.setValue(QStringLiteral("appearance/ui_font_size"), 10);
    s.sync();
    ThemeManager::invalidateTypographyCache();
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    QCoreApplication::processEvents();
  }

  void screenshotsAndRowHeightsAcrossThemesAndFontSizes() {
    MainWindow mw;
    mw.resize(1280, 760);

    auto& tm = ThemeManager::instance();
    const QString settingsPath = ConfigManager::debuggerSettingsPath();
    auto setUiFontPt = [&](int pt) {
      QSettings s(settingsPath, QSettings::IniFormat);
      s.setValue(QStringLiteral("appearance/ui_font_size"), pt);
      s.sync();
      ThemeManager::invalidateTypographyCache();
    };

    struct Spec {
      QString themeId;
      int fontPt;
      QString tag;
    };
    const QList<Spec> specs = {
        {QStringLiteral("gridlock_slate"), 10, QStringLiteral("dark_10pt")},
        {QStringLiteral("daylight_light"), 10, QStringLiteral("light_10pt")},
        {QStringLiteral("gridlock_slate"), 14, QStringLiteral("dark_14pt")},
    };

    QStringList failures;
    for (const Spec& sp : specs) {
      setUiFontPt(sp.fontPt);
      tm.applyTheme(sp.themeId, false);

      PreferencesDialog prefs(&mw, /*lazyPages=*/false, /*initialPage=*/3);
      prefs.resize(1200, 720);
      prefs.show();
      QCoreApplication::processEvents();
      maybeDumpWidget(&prefs, sp.tag);

      KeybindingsSettingsPage* page = prefs.keybindingsPage();
      QVERIFY(page != nullptr);
      QTreeWidget* tree = page->tree();
      QVERIFY(tree != nullptr && tree->topLevelItemCount() > 0);
      QTreeWidgetItem* firstCat = tree->topLevelItem(0);
      QVERIFY(firstCat && firstCat->childCount() > 0);
      QTreeWidgetItem* leaf = firstCat->child(0);
      tree->scrollToItem(leaf);
      QCoreApplication::processEvents();

      const QRect itemRect = tree->visualItemRect(leaf);
      const int fmH = QFontMetrics(ThemeManager::uiFont()).height();
      const int minRequiredH = fmH + 8;
      qInfo().noquote() << QStringLiteral("[729 %1] rowH=%2 fmH=%3 minReq=%4")
                               .arg(sp.tag)
                               .arg(itemRect.height())
                               .arg(fmH)
                               .arg(minRequiredH);
      if (itemRect.height() < minRequiredH) {
        failures << QStringLiteral("[%1] tree row height %2 < fmH+8 (%3)")
                        .arg(sp.tag)
                        .arg(itemRect.height())
                        .arg(minRequiredH);
      }

      if (sp.tag == QLatin1String("dark_10pt")) {
        if (auto* advBtn = page->findChild<QToolButton*>(QStringLiteral("keybindingsAdvancedToggleBtn"))) {
          advBtn->click();
          QCoreApplication::processEvents();
          maybeDumpWidget(&prefs, QStringLiteral("dark_10pt_advanced"));
        }
      }
    }
    QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
  }

  void unifiedHeadingTerminologyCollapsedAdvancedDrawerAndPersistence() {
    MainWindow mw;
    PreferencesDialog prefs(&mw, /*lazyPages=*/false, /*initialPage=*/3);
    prefs.resize(1200, 720);
    prefs.show();
    QCoreApplication::processEvents();

    KeybindingsSettingsPage* page = prefs.keybindingsPage();
    QVERIFY(page != nullptr);

    // 1. Sidebar label matches page heading.
    auto* catTree = prefs.findChild<QTreeWidget*>(QStringLiteral("preferencesCategoryTree"));
    QVERIFY(catTree != nullptr);
    QString sidebarLabel;
    for (int i = 0; i < catTree->topLevelItemCount(); ++i) {
      if (catTree->topLevelItem(i)->data(0, Qt::UserRole).toInt() == 3) {
        sidebarLabel = catTree->topLevelItem(i)->text(0).trimmed();
        break;
      }
    }
    auto* heading = page->findChild<QLabel*>(QStringLiteral("heading"));
    QVERIFY(heading != nullptr);
    QCOMPARE(stripHtmlTags(heading->text()), sidebarLabel);

    auto* hintLbl = page->findChild<QLabel*>(QStringLiteral("keybindingsHintLabel"));
    QVERIFY2(hintLbl != nullptr && !hintLbl->text().trimmed().isEmpty(),
             "Keybindings page must show concise helper hint below heading");

    // 2. Updated button & filter labels.
    QCOMPARE(page->whatKeyButton()->text(), QStringLiteral("Press Key to Find..."));
    QCOMPARE(page->bindButton()->text(), QStringLiteral("Change Shortcut..."));
    QCOMPARE(page->clearShortcutButton()->text(), QStringLiteral("Clear"));
    QCOMPARE(page->resetSelectedButton()->text(), QStringLiteral("Reset"));
    QCOMPARE(page->resetCategoryButton()->text(), QStringLiteral("Reset Category"));
    QCOMPARE(page->resetDefaultsButton()->text(), QStringLiteral("Reset All..."));

    QComboBox* filterCombo = page->statusFilterCombo();
    QVERIFY(filterCombo != nullptr);
    QVERIFY(filterCombo->findData(QStringLiteral("all")) >= 0);
    QVERIFY(filterCombo->findData(QStringLiteral("assigned")) >= 0);
    QVERIFY(filterCombo->findData(QStringLiteral("modified")) >= 0);
    QVERIFY(filterCombo->findData(QStringLiteral("conflicts")) >= 0);
    QVERIFY(filterCombo->findData(QStringLiteral("unbound")) >= 0);
    QCOMPARE(filterCombo->itemText(filterCombo->findData(QStringLiteral("unbound"))),
             QStringLiteral("Unassigned"));

    // 3. No ambiguous "What-Key Popup Delay" anywhere on the page.
    for (QLabel* lbl : page->findChildren<QLabel*>()) {
      QVERIFY2(!lbl->text().contains(QStringLiteral("What-Key Popup Delay"), Qt::CaseInsensitive),
               qPrintable(QStringLiteral("Ambiguous label still present: '%1'").arg(lbl->text())));
    }

    // 4. Advanced Key Options drawer starts collapsed, contains Vim <leader> Key + Key-Chord Popup Delay,
    // and persists existing config.toml keys unchanged.
    auto* advToggle = page->findChild<QToolButton*>(QStringLiteral("keybindingsAdvancedToggleBtn"));
    auto* advDrawer = page->findChild<QWidget*>(QStringLiteral("keybindingsAdvancedDrawer"));
    QVERIFY2(advToggle != nullptr, "Missing keybindingsAdvancedToggleBtn");
    QVERIFY2(advDrawer != nullptr, "Missing keybindingsAdvancedDrawer");
    QVERIFY(!advToggle->isChecked());
    QVERIFY(!advDrawer->isVisibleTo(page));

    auto* leaderCombo = advDrawer->findChild<QComboBox*>(QStringLiteral("leaderKeyCombo"));
    auto* delaySpin = advDrawer->findChild<QSpinBox*>(QStringLiteral("whatKeyDelaySpin"));
    QVERIFY2(leaderCombo != nullptr, "leaderKeyCombo must reside inside Advanced Key Options drawer");
    QVERIFY2(delaySpin != nullptr, "whatKeyDelaySpin must reside inside Advanced Key Options drawer");

    bool foundChordDelayLabel = false;
    for (QLabel* lbl : advDrawer->findChildren<QLabel*>()) {
      if (lbl->text().contains(QStringLiteral("Key-Chord Popup Delay"), Qt::CaseInsensitive)) {
        foundChordDelayLabel = true;
      }
    }
    QVERIFY2(foundChordDelayLabel, "Advanced Key Options must label delay as 'Key-Chord Popup Delay'");

    advToggle->click();
    QCoreApplication::processEvents();
    QVERIFY(advToggle->isChecked());
    QVERIFY(advDrawer->isVisibleTo(page));

    leaderCombo->setCurrentIndex(leaderCombo->findData(QStringLiteral(",")));
    delaySpin->setValue(500);
    prefs.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
    QCoreApplication::processEvents();

    QCOMPARE(ConfigManager::instance().leaderKeyNotation(), QStringLiteral(","));
    QCOMPARE(ConfigManager::instance().whatKeyDelayMs(), 500);
  }

  void honestActionButtonStatesSortingAndCaptureSuppression() {
    MainWindow mw;
    mw.resize(1280, 760);

    // Sync MainWindow actions first, then wire test hook cleanly so File & Project actions are present.
    auto& sm = ShortcutManager::instance();
    sm.syncMenuActionsFromMainWindow();

    PreferencesDialog prefs(&mw, /*lazyPages=*/false, /*initialPage=*/3);
    prefs.resize(1200, 720);
    prefs.show();
    QCoreApplication::processEvents();

    KeybindingsSettingsPage* page = prefs.keybindingsPage();
    QVERIFY(page != nullptr);
    QTreeWidget* tree = page->tree();
    QVERIFY(tree != nullptr);

    // 1. Assigned-first sorting inside File & Project category.
    QTreeWidgetItem* fileCat = nullptr;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
      if (tree->topLevelItem(i)->data(0, Qt::UserRole + 2).toString() == QLatin1String("File & Project")) {
        fileCat = tree->topLevelItem(i);
        break;
      }
    }
    QVERIFY2(fileCat != nullptr && fileCat->childCount() >= 2, "Expected File & Project category with actions");
    bool seenUnassigned = false;
    int assignedCount = 0;
    QTreeWidgetItem* sampleUnassignedItem = nullptr;
    QTreeWidgetItem* sampleBoundItem = nullptr;
    for (int c = 0; c < fileCat->childCount(); ++c) {
      QTreeWidgetItem* child = fileCat->child(c);
      const bool bound = !child->data(1, Qt::UserRole + 1).value<QKeySequence>().isEmpty();
      if (bound) {
        ++assignedCount;
        if (!sampleBoundItem) sampleBoundItem = child;
        QVERIFY2(!seenUnassigned,
                 qPrintable(QStringLiteral("Assigned action '%1' appeared after an unassigned row in File & Project")
                                .arg(child->text(0))));
      } else {
        seenUnassigned = true;
        if (!sampleUnassignedItem) sampleUnassignedItem = child;
      }
    }
    QVERIFY2(assignedCount > 0, "Expected at least one assigned action in File & Project");

    // Locate an unassigned unmodified action across the tree if File & Project had none.
    if (!sampleUnassignedItem) {
      for (int i = 0; i < tree->topLevelItemCount() && !sampleUnassignedItem; ++i) {
        QTreeWidgetItem* cat = tree->topLevelItem(i);
        for (int c = 0; c < cat->childCount(); ++c) {
          QTreeWidgetItem* ch = cat->child(c);
          if (ch->data(1, Qt::UserRole + 1).value<QKeySequence>().isEmpty()) {
            sampleUnassignedItem = ch;
            break;
          }
        }
      }
    }
    QVERIFY2(sampleBoundItem != nullptr, "Expected a bound unmodified action");
    QVERIFY2(sampleUnassignedItem != nullptr, "Expected an unassigned unmodified action");

    // 2. Initially 0 modified shortcuts -> Reset All... must be disabled!
    QVERIFY2(!page->resetDefaultsButton()->isEnabled(), "Reset All... must be disabled when 0 shortcuts are modified");

    // 3. Selecting a category header disables Change Shortcut..., Clear, Reset, and unmodified Reset Category.
    tree->setCurrentItem(fileCat);
    QCoreApplication::processEvents();
    QVERIFY(!page->bindButton()->isEnabled());
    QVERIFY(!page->clearShortcutButton()->isEnabled());
    QVERIFY(!page->resetSelectedButton()->isEnabled());
    QVERIFY(!page->resetCategoryButton()->isEnabled());

    // 4. Selecting an unassigned, unmodified leaf row -> Change enabled, Clear disabled, Reset disabled.
    tree->setCurrentItem(sampleUnassignedItem);
    QCoreApplication::processEvents();
    QVERIFY(page->bindButton()->isEnabled());
    QVERIFY2(!page->clearShortcutButton()->isEnabled(), "Clear must be disabled for an already-unassigned action");
    QVERIFY2(!page->resetSelectedButton()->isEnabled(), "Reset must be disabled for an unmodified action");

    // 5. Selecting a bound, unmodified leaf row -> Change enabled, Clear enabled, Reset disabled.
    QVERIFY(page->selectActionById(QStringLiteral("debug.continue")));
    QCoreApplication::processEvents();
    QVERIFY(page->bindButton()->isEnabled());
    QVERIFY(page->clearShortcutButton()->isEnabled());
    QVERIFY2(!page->resetSelectedButton()->isEnabled(), "Reset must be disabled for an unmodified bound action");
    QVERIFY(!page->resetCategoryButton()->isEnabled());

    // Right-click context menu on leaf rows mirrors exact same enable/disable rules.
    {
      auto unassignedMenu = page->createRowContextMenuForTesting(sampleUnassignedItem);
      QVERIFY(unassignedMenu != nullptr);
      auto* ctxChange = unassignedMenu->findChild<QAction*>(QStringLiteral("keybindingsCtxChangeShortcut"));
      auto* ctxClear = unassignedMenu->findChild<QAction*>(QStringLiteral("keybindingsCtxClearShortcut"));
      auto* ctxReset = unassignedMenu->findChild<QAction*>(QStringLiteral("keybindingsCtxResetShortcut"));
      QVERIFY(ctxChange && ctxClear && ctxReset);
      QVERIFY(ctxChange->isEnabled());
      QVERIFY(!ctxClear->isEnabled());
      QVERIFY(!ctxReset->isEnabled());
    }

    // 6. Modifying debug.continue enables Reset, Reset Category (with category name in tooltip), and Reset All...
    page->applyStagedRebind(QStringLiteral("debug.continue"), QKeySequence(QStringLiteral("Ctrl+Alt+F5")),
                            KeyCaptureDialog::Resolution::Save);
    QCoreApplication::processEvents();
    QVERIFY(page->resetSelectedButton()->isEnabled());
    QVERIFY(page->resetCategoryButton()->isEnabled());
    QVERIFY2(page->resetCategoryButton()->toolTip().contains(QStringLiteral("Debug & Breakpoints")),
             qPrintable(QStringLiteral("Reset Category tooltip must name active category, got: '%1'")
                            .arg(page->resetCategoryButton()->toolTip())));
    QVERIFY(page->resetDefaultsButton()->isEnabled());
    QTreeWidgetItem* contItem = page->findActionItem(QStringLiteral("debug.continue"));
    QVERIFY(contItem && contItem->text(4).contains(QStringLiteral("Modified")));

    // Reset All... asks confirmation with exact modified count; declining preserves staged edits, accepting resets.
    int confirmedCount = -1;
    QString confirmedPrompt;
    bool allowReset = false;
    page->setResetAllConfirmCallbackForTesting([&](int count, const QString& prompt) {
      confirmedCount = count;
      confirmedPrompt = prompt;
      return allowReset;
    });
    page->resetDefaultsButton()->click();
    QCoreApplication::processEvents();
    QCOMPARE(confirmedCount, 1);
    QVERIFY(confirmedPrompt.contains(QStringLiteral("1")));
    QVERIFY(page->resetDefaultsButton()->isEnabled());

    allowReset = true;
    page->resetDefaultsButton()->click();
    QCoreApplication::processEvents();
    QVERIFY(!page->resetSelectedButton()->isEnabled());
    QVERIFY(!page->resetCategoryButton()->isEnabled());
    QVERIFY(!page->resetDefaultsButton()->isEnabled());

    // 7. Press Key to Find... captures Alt+B without toggling Git Blame.
    int gitBlameCalls = 0;
    QObject hostGuard;
    ShortcutManager::HostHooks hooks;
    hooks.hostObject = &hostGuard;
    hooks.toggleGitBlame = [&gitBlameCalls]() { ++gitBlameCalls; };
    sm.initialize(std::move(hooks));
    page->whatKeyButton()->click();
    QCoreApplication::processEvents();
    QVERIFY(page->isWhatKeyCaptureActive());
    QVERIFY(sm.isCaptureSuspended());
    QKeyEvent altBEv(QEvent::KeyPress, Qt::Key_B, Qt::AltModifier, QStringLiteral("b"));
    QVERIFY(!sm.handleKeyPress(page, &altBEv));
    page->handleWhatKeyEvent(&altBEv);
    QCoreApplication::processEvents();
    QCOMPARE(gitBlameCalls, 0);
    page->stopWhatKeyCapture();
  }

 private:
  std::unique_ptr<QTemporaryDir> m_tmpDir;
  std::unique_ptr<ScopedEnvGuard> m_cfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgStateGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCacheGuard;
};

QTEST_MAIN(TestKeybindingsUxPolish)
#include "test_keybindings_ux_polish.moc"
