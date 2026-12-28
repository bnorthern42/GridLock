/**
 * @file test_keybind_whatkey_preferences.cpp
 * @brief Verifies categorized KeybindingsSettingsPage tree, plugin action grouping,
 *        interactive What-Key capture with ShortcutManager suppression, KeyCaptureDialog
 *        conflict resolution, Preferences Apply/Cancel staging, filters, resets, and theme/a11y.
 */

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSet>
#include <QTemporaryDir>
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

using gridlock::core::ConfigManager;
using gridlock::core::ShortcutManager;
using gridlock::core::ThemeManager;
using gridlock::ui::KeyCaptureConflict;
using gridlock::ui::KeyCaptureDialog;
using gridlock::ui::KeybindingsSettingsPage;
using gridlock::ui::MainWindow;
using gridlock::ui::PreferencesDialog;
using gridlock::ui_test::ScopedEnvGuard;

class TestKeybindWhatKeyPreferences : public QObject {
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
    QVERIFY(ConfigManager::instance().configFilePath().startsWith(m_tmpDir->path()));
  }

  void cleanup() {
    auto& sm = ShortcutManager::instance();
    sm.unregisterPluginAction(QStringLiteral("plugin.demo.inspect"));
    sm.resetAllToDefaults(true);
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    QCoreApplication::processEvents();
  }

  void categorizedTreeCoversAllActionsIncludingPluginsWithZeroDuplicates() {
    MainWindow mw;
    mw.resize(1200, 760);
    auto& sm = ShortcutManager::instance();
    sm.registerPluginAction(QStringLiteral("plugin.demo.inspect"),
                            QStringLiteral("Demo Plugin Inspect"),
                            QKeySequence(QStringLiteral("Ctrl+Alt+Shift+D")));

    PreferencesDialog prefs;
    KeybindingsSettingsPage* page = prefs.keybindingsPage();
    QVERIFY(page != nullptr);
    QTreeWidget* tree = page->tree();
    QVERIFY(tree != nullptr);
    QVERIFY(tree->topLevelItemCount() >= 6);

    QSet<QString> seenIds;
    bool foundPluginUnderPlugins = false;
    bool foundGitBlameUnderGit = false;

    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
      QTreeWidgetItem* catItem = tree->topLevelItem(i);
      QVERIFY(catItem != nullptr);
      const QString catName = catItem->data(0, Qt::UserRole + 2).toString();
      QVERIFY2(!catName.trimmed().isEmpty(), "Every category node must have a non-empty name");
      QVERIFY(catItem->childCount() > 0);
      for (int c = 0; c < catItem->childCount(); ++c) {
        QTreeWidgetItem* child = catItem->child(c);
        const QString id = child->data(0, Qt::UserRole).toString();
        QVERIFY2(!id.isEmpty(), "Every action row must store a non-empty action ID");
        QVERIFY2(!seenIds.contains(id), qPrintable(QStringLiteral("Duplicate action ID in tree: %1").arg(id)));
        seenIds.insert(id);
        if (id == QLatin1String("plugin.demo.inspect") && catName == QLatin1String("Plugins")) {
          foundPluginUnderPlugins = true;
        }
        if (id == QLatin1String("git.toggle_blame") && catName == QLatin1String("Git")) {
          foundGitBlameUnderGit = true;
        }
      }
    }

    QVERIFY2(foundPluginUnderPlugins, "Plugin action must appear under the Plugins category");
    QVERIFY2(foundGitBlameUnderGit, "git.toggle_blame must appear under the Git category");
    for (const auto& b : sm.registeredBindings()) {
      if (!b.id.isEmpty()) {
        QVERIFY2(seenIds.contains(b.id), qPrintable(QStringLiteral("Missing ShortcutManager action: %1").arg(b.id)));
      }
    }
  }

  void whatKeyCaptureSuppressesGlobalDispatchIdentifiesGitBlameAndJumps() {
    auto& sm = ShortcutManager::instance();
    int gitBlameInvocations = 0;
    QObject hostGuard;
    ShortcutManager::HostHooks hooks;
    hooks.hostObject = &hostGuard;
    hooks.toggleGitBlame = [&gitBlameInvocations]() { ++gitBlameInvocations; };
    sm.initialize(std::move(hooks));

    PreferencesDialog prefs;
    KeybindingsSettingsPage* page = prefs.keybindingsPage();
    QVERIFY(page != nullptr);

    auto* whatKeyBtn = page->findChild<QPushButton*>(QStringLiteral("prefsKeybindWhatKeyBtn"));
    QVERIFY(whatKeyBtn != nullptr);
    whatKeyBtn->click();
    QCoreApplication::processEvents();

    QVERIFY(page->isWhatKeyCaptureActive());
    QVERIFY(sm.isCaptureSuspended());

    // Even if ShortcutManager::handleKeyPress receives Alt+B directly while capturing, it must NOT execute.
    QKeyEvent altBEv(QEvent::KeyPress, Qt::Key_B, Qt::AltModifier, QStringLiteral("b"));
    QVERIFY(!sm.handleKeyPress(page, &altBEv));
    QCOMPARE(gitBlameInvocations, 0);

    // Feed Alt+B into What-Key capture.
    page->handleWhatKeyEvent(&altBEv);
    QCoreApplication::processEvents();
    QCOMPARE(gitBlameInvocations, 0);

    auto* seqLbl = page->findChild<QLabel*>(QStringLiteral("prefsWhatKeySequenceLabel"));
    auto* diagLbl = page->findChild<QLabel*>(QStringLiteral("prefsWhatKeyDiagLabel"));
    auto* matchesLbl = page->findChild<QLabel*>(QStringLiteral("prefsWhatKeyMatchesLabel"));
    auto* jumpBtn = page->findChild<QPushButton*>(QStringLiteral("prefsWhatKeyJumpBtn"));
    QVERIFY(seqLbl && diagLbl && matchesLbl && jumpBtn);

    QVERIFY(seqLbl->text().contains(QStringLiteral("Alt+B")));
    QVERIFY(diagLbl->text().contains(QStringLiteral("Key_B")));
    QVERIFY(diagLbl->text().contains(QStringLiteral("Alt")));
    QVERIFY(matchesLbl->text().contains(QStringLiteral("Git Blame"), Qt::CaseInsensitive));
    QVERIFY(jumpBtn->isEnabled());

    // Clicking Jump to Action exits capture and selects git.toggle_blame in the tree.
    jumpBtn->click();
    QCoreApplication::processEvents();
    QVERIFY(!page->isWhatKeyCaptureActive());
    QVERIFY(!sm.isCaptureSuspended());
    QTreeWidgetItem* cur = page->tree()->currentItem();
    QVERIFY(cur != nullptr);
    QCOMPARE(cur->data(0, Qt::UserRole).toString(), QStringLiteral("git.toggle_blame"));
  }

  void rebindConflictResolutionApplyAndCancelStaging() {
    auto& sm = ShortcutManager::instance();
    QObject hostGuard;
    ShortcutManager::HostHooks hooks;
    hooks.hostObject = &hostGuard;
    sm.initialize(std::move(hooks));

    const QKeySequence origContinue = sm.shortcutForAction(QStringLiteral("debug.continue"));
    const QKeySequence origStepOver = sm.shortcutForAction(QStringLiteral("debug.step_over"));
    QCOMPARE(origContinue, QKeySequence(Qt::Key_F5));
    QCOMPARE(origStepOver, QKeySequence(Qt::Key_F10));

    // 1. Verify KeyCaptureDialog detects conflict with debug.continue when binding F5 onto debug.step_over.
    {
      PreferencesDialog prefs;
      KeybindingsSettingsPage* page = prefs.keybindingsPage();
      QVERIFY(page != nullptr);

      KeyCaptureDialog dlg(
          QStringLiteral("Step Over"), QStringLiteral("Global"), origStepOver,
          [page](const QKeySequence& seq) {
            return page->findStagedConflicts(QStringLiteral("debug.step_over"), seq);
          },
          page);

      QVERIFY2(dlg.minimumWidth() >= 420, "KeyCaptureDialog must have minimumWidth >= 420");
      QVERIFY(sm.isCaptureSuspended());

      QKeyEvent f5Ev(QEvent::KeyPress, Qt::Key_F5, Qt::NoModifier);
      dlg.processCapturedKeyEvent(&f5Ev);
      QCoreApplication::processEvents();

      QCOMPARE(dlg.capturedSequence(), QKeySequence(Qt::Key_F5));
      QCOMPARE(dlg.conflicts().size(), 1);
      QCOMPARE(dlg.conflicts().at(0).actionId, QStringLiteral("debug.continue"));

      auto* conflictLbl = dlg.findChild<QLabel*>(QStringLiteral("keyCaptureConflictLabel"));
      auto* replaceBtn = dlg.findChild<QPushButton*>(QStringLiteral("keyCaptureReplaceBtn"));
      QVERIFY(conflictLbl && !conflictLbl->isHidden() && conflictLbl->text().contains(QStringLiteral("Continue Execution")));
      QVERIFY(replaceBtn && !replaceBtn->isHidden());

      replaceBtn->click();
      QCOMPARE(dlg.result(), static_cast<int>(QDialog::Accepted));
      QCOMPARE(dlg.resolution(), KeyCaptureDialog::Resolution::ReplaceConflicting);

      // Apply staged rebind in page -> Cancel in Preferences discards everything.
      page->applyStagedRebind(QStringLiteral("debug.step_over"), dlg.capturedSequence(), dlg.resolution());
      QCOMPARE(sm.shortcutForAction(QStringLiteral("debug.step_over")), QKeySequence(Qt::Key_F10));
      QCOMPARE(sm.shortcutForAction(QStringLiteral("debug.continue")), QKeySequence(Qt::Key_F5));

      prefs.reject();
      QCoreApplication::processEvents();
      QCOMPARE(sm.shortcutForAction(QStringLiteral("debug.step_over")), QKeySequence(Qt::Key_F10));
      QCOMPARE(sm.shortcutForAction(QStringLiteral("debug.continue")), QKeySequence(Qt::Key_F5));
    }

    // 2. Now rebind and click Apply -> persists cleanly to ShortcutManager & ConfigManager.
    {
      PreferencesDialog prefs;
      KeybindingsSettingsPage* page = prefs.keybindingsPage();
      QVERIFY(page != nullptr);
      page->applyStagedRebind(QStringLiteral("debug.step_over"), QKeySequence(Qt::Key_F5),
                              KeyCaptureDialog::Resolution::ReplaceConflicting);
      auto* box = prefs.findChild<QDialogButtonBox*>();
      QVERIFY(box != nullptr);
      box->button(QDialogButtonBox::Apply)->click();
      QCoreApplication::processEvents();

      QCOMPARE(sm.shortcutForAction(QStringLiteral("debug.step_over")), QKeySequence(Qt::Key_F5));
      QVERIFY(sm.shortcutForAction(QStringLiteral("debug.continue")).isEmpty());
      QCOMPARE(ConfigManager::instance().customShortcuts().value(QStringLiteral("debug.step_over")),
               QKeySequence(Qt::Key_F5));
      QVERIFY(ConfigManager::instance().customShortcuts().contains(QStringLiteral("debug.continue")));
    }
  }

  void filterModesAndResetControlsWork() {
    auto& sm = ShortcutManager::instance();
    QObject hostGuard;
    ShortcutManager::HostHooks hooks;
    hooks.hostObject = &hostGuard;
    sm.initialize(std::move(hooks));

    PreferencesDialog prefs;
    KeybindingsSettingsPage* page = prefs.keybindingsPage();
    QVERIFY(page != nullptr);

    // Stage one modified binding, one conflict (KeepBoth), and one unbound action.
    page->applyStagedRebind(QStringLiteral("debug.step_over"), QKeySequence(Qt::Key_F5),
                            KeyCaptureDialog::Resolution::KeepBoth);
    page->applyStagedRebind(QStringLiteral("debug.step_into"), QKeySequence(),
                            KeyCaptureDialog::Resolution::Save);

    QTreeWidgetItem* stepOverItem = page->findActionItem(QStringLiteral("debug.step_over"));
    QTreeWidgetItem* stepIntoItem = page->findActionItem(QStringLiteral("debug.step_into"));
    QTreeWidgetItem* contItem = page->findActionItem(QStringLiteral("debug.continue"));
    QVERIFY(stepOverItem && stepIntoItem && contItem);
    QVERIFY(stepOverItem->text(4).contains(QStringLiteral("Modified")));
    QVERIFY(stepOverItem->text(4).contains(QStringLiteral("Conflict")));

    // Filter: Modified.
    page->statusFilterCombo()->setCurrentIndex(page->statusFilterCombo()->findData(QStringLiteral("modified")));
    QCoreApplication::processEvents();
    QVERIFY(!stepOverItem->isHidden());
    QVERIFY(!stepIntoItem->isHidden());
    QVERIFY(contItem->isHidden());

    // Filter: Conflicts.
    page->statusFilterCombo()->setCurrentIndex(page->statusFilterCombo()->findData(QStringLiteral("conflicts")));
    QCoreApplication::processEvents();
    QVERIFY(!stepOverItem->isHidden());
    QVERIFY(!contItem->isHidden());
    QVERIFY(stepIntoItem->isHidden());

    // Filter: Unbound.
    page->statusFilterCombo()->setCurrentIndex(page->statusFilterCombo()->findData(QStringLiteral("unbound")));
    QCoreApplication::processEvents();
    QVERIFY(!stepIntoItem->isHidden());
    QVERIFY(stepOverItem->isHidden());

    // Filter: All + text query by key sequence.
    page->statusFilterCombo()->setCurrentIndex(0);
    page->filterEdit()->setText(QStringLiteral("Alt+B"));
    QCoreApplication::processEvents();
    QTreeWidgetItem* blameItem = page->findActionItem(QStringLiteral("git.toggle_blame"));
    QVERIFY(blameItem && !blameItem->isHidden());
    QVERIFY(stepIntoItem->isHidden());

    // Reset Selected restores default cleanly.
    page->filterEdit()->clear();
    QVERIFY(page->selectActionById(QStringLiteral("debug.step_over")));
    page->resetSelectedButton()->click();
    QCoreApplication::processEvents();
    QCOMPARE(stepOverItem->data(1, Qt::UserRole + 1).value<QKeySequence>(), QKeySequence(Qt::Key_F10));
    QVERIFY(!stepOverItem->text(4).contains(QStringLiteral("Modified")));
  }

  void themeAccessibilityAndFocusRings() {
    auto& sm = ShortcutManager::instance();
    QObject hostGuard;
    ShortcutManager::HostHooks hooks;
    hooks.hostObject = &hostGuard;
    sm.initialize(std::move(hooks));

    PreferencesDialog prefs;
    KeybindingsSettingsPage* page = prefs.keybindingsPage();
    QVERIFY(page != nullptr);

    for (auto* btn : page->findChildren<QPushButton*>()) {
      QVERIFY2(!btn->accessibleName().trimmed().isEmpty(),
               qPrintable(QStringLiteral("Missing accessibleName on QPushButton '%1'").arg(btn->objectName())));
    }
    for (auto* edit : page->findChildren<QLineEdit*>()) {
      if (qobject_cast<QComboBox*>(edit->parentWidget()) || qobject_cast<QAbstractSpinBox*>(edit->parentWidget())) {
        continue;
      }
      QVERIFY2(!edit->accessibleName().trimmed().isEmpty(),
               qPrintable(QStringLiteral("Missing accessibleName on QLineEdit '%1'").arg(edit->objectName())));
    }

    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    KeyCaptureDialog dlg(QStringLiteral("Continue Execution"), QStringLiteral("Global"),
                         QKeySequence(Qt::Key_F5), {}, page);
    QVERIFY(dlg.minimumWidth() >= 420);
    QVERIFY(dlg.styleSheet().contains(QStringLiteral(":focus")));
    const QString darkQss = dlg.styleSheet();

    ThemeManager::instance().applyTheme(QStringLiteral("daylight_light"), false);
    dlg.reloadStyle();
    QVERIFY(dlg.styleSheet().contains(QStringLiteral(":focus")));
    QVERIFY(dlg.styleSheet() != darkQss);
    for (auto* btn : dlg.findChildren<QPushButton*>()) {
      QVERIFY2(!btn->accessibleName().trimmed().isEmpty(),
               qPrintable(QStringLiteral("Missing accessibleName on KeyCaptureDialog button '%1'").arg(btn->objectName())));
    }
  }

 private:
  std::unique_ptr<QTemporaryDir> m_tmpDir;
  std::unique_ptr<ScopedEnvGuard> m_cfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgStateGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCacheGuard;
};

QTEST_MAIN(TestKeybindWhatKeyPreferences)
#include "test_keybind_whatkey_preferences.moc"
