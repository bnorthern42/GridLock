/**
 * @file test_open_project_window_choice.cpp
 * @brief Verifies "This Window / New Window" prompt dialog, "Do not ask again" persistence,
 *        Preferences Behavior setting round-trip, sibling-window focus, empty/same-workspace edge cases,
 *        and untrusted workspace preservation.
 */

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPushButton>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/dialogs/project/OpenProjectWindowDialog.hpp"
#include "ui/mainwindow/MainWindow.hpp"

using gridlock::core::ConfigManager;
using gridlock::core::ThemeManager;
using gridlock::ui::MainWindow;
using gridlock::ui::OpenProjectWindowDialog;
using gridlock::ui::PreferencesDialog;
using gridlock::ui_test::ScopedEnvGuard;

namespace {

QString canonDir(const QString& p) {
  const QFileInfo fi(p);
  return !fi.canonicalFilePath().isEmpty() ? QDir::cleanPath(fi.canonicalFilePath())
                                           : QDir::cleanPath(fi.absoluteFilePath());
}

}  // namespace

class TestOpenProjectWindowChoice : public QObject {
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
    ConfigManager::instance().setOpenProjectWindowMode(ConfigManager::OpenProjectWindowMode::Ask);
    ThemeManager::instance().applyTheme(QStringLiteral("gridlock_slate"), false);
    QCoreApplication::processEvents();
  }

  void dialogUiControlsThemeAndDontAskBehavior() {
    OpenProjectWindowDialog dlg(QStringLiteral("/tmp/demo_project"));
    QVERIFY2(dlg.minimumWidth() >= 420, "OpenProjectWindowDialog must have minimumWidth >= 420");
    QCOMPARE(dlg.objectName(), QStringLiteral("openProjectWindowDialog"));
    QVERIFY(dlg.styleSheet().contains(QStringLiteral(":focus")));

    auto* thisBtn = dlg.findChild<QPushButton*>(QStringLiteral("openProjectThisWindowBtn"));
    auto* newBtn = dlg.findChild<QPushButton*>(QStringLiteral("openProjectNewWindowBtn"));
    auto* cancelBtn = dlg.findChild<QPushButton*>(QStringLiteral("openProjectCancelBtn"));
    auto* dontAsk = dlg.findChild<QCheckBox*>(QStringLiteral("openProjectDontAskCheck"));
    QVERIFY(thisBtn && newBtn && cancelBtn && dontAsk);

    for (auto* btn : {thisBtn, newBtn, cancelBtn}) {
      QVERIFY2(!btn->accessibleName().trimmed().isEmpty(), qPrintable(btn->objectName()));
    }
    QVERIFY(!dontAsk->accessibleName().trimmed().isEmpty());

    // Theme switch updates QSS cleanly.
    const QString darkQss = dlg.styleSheet();
    ThemeManager::instance().applyTheme(QStringLiteral("daylight_light"), false);
    dlg.reloadStyle();
    QVERIFY(dlg.styleSheet() != darkQss);
    QVERIFY(dlg.styleSheet().contains(QStringLiteral(":focus")));

    // Check "Do not ask again" and click Cancel -> choice is Cancel.
    dontAsk->setChecked(true);
    cancelBtn->click();
    QCOMPARE(dlg.choice(), OpenProjectWindowDialog::Choice::Cancel);
    QCOMPARE(dlg.result(), static_cast<int>(QDialog::Rejected));
  }

  void defaultAskModeThisNewAndCancelRouting() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString wsA = root.filePath(QStringLiteral("ws_a"));
    const QString wsB = root.filePath(QStringLiteral("ws_b"));
    QVERIFY(QDir().mkpath(wsA));
    QVERIFY(QDir().mkpath(wsB));

    MainWindow mw;
    mw.resize(1200, 760);

    QStringList launchedNewWindows;
    mw.setNewWindowLauncherForTesting([&](const QString& target) {
      launchedNewWindows.append(target);
      return true;
    });

    int promptCount = 0;
    OpenProjectWindowDialog::Choice nextChoice = OpenProjectWindowDialog::Choice::Cancel;
    bool nextDontAsk = false;
    mw.setOpenProjectWindowPromptForTesting([&](const QString&) {
      ++promptCount;
      return std::make_pair(static_cast<int>(nextChoice), nextDontAsk);
    });

    // 1. No workspace open -> opens wsA directly with zero prompts.
    QVERIFY(mw.openWorkspaceWithWindowChoice(wsA));
    QCOMPARE(promptCount, 0);
    QCOMPARE(mw.activeWorkspaceDirectory(), canonDir(wsA));

    // 2. Opening same canonical workspace -> zero prompt and zero new window.
    QVERIFY(mw.openWorkspaceWithWindowChoice(wsA));
    QCOMPARE(promptCount, 0);
    QVERIFY(launchedNewWindows.isEmpty());

    // 3. Cancel leaves wsA active and does nothing.
    nextChoice = OpenProjectWindowDialog::Choice::Cancel;
    nextDontAsk = false;
    QVERIFY(!mw.openWorkspaceWithWindowChoice(wsB));
    QCOMPARE(promptCount, 1);
    QCOMPARE(mw.activeWorkspaceDirectory(), canonDir(wsA));
    QVERIFY(launchedNewWindows.isEmpty());

    // 4. New Window invokes launcher for wsB, leaves wsA open, and NEVER auto-trusts wsB.
    nextChoice = OpenProjectWindowDialog::Choice::NewWindow;
    nextDontAsk = false;
    bool openedNew = false;
    QVERIFY(mw.openWorkspaceWithWindowChoice(wsB, QString(), &openedNew));
    QVERIFY(openedNew);
    QCOMPARE(promptCount, 2);
    QCOMPARE(mw.activeWorkspaceDirectory(), canonDir(wsA));
    QCOMPARE(launchedNewWindows, QStringList{canonDir(wsB)});
    QVERIFY2(!ConfigManager::instance().isWorkspaceTrusted(canonDir(wsB)),
             "Opening workspace in a new window must never auto-trust it");

    // 5. This Window switches active workspace from wsA -> wsB.
    nextChoice = OpenProjectWindowDialog::Choice::ThisWindow;
    nextDontAsk = false;
    openedNew = true;
    QVERIFY(mw.openWorkspaceWithWindowChoice(wsB, QString(), &openedNew));
    QVERIFY(!openedNew);
    QCOMPARE(promptCount, 3);
    QCOMPARE(mw.activeWorkspaceDirectory(), canonDir(wsB));
  }

  void doNotAskAgainAndPreferencesRoundTrip() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString wsA = root.filePath(QStringLiteral("proj_a"));
    const QString wsB = root.filePath(QStringLiteral("proj_b"));
    const QString wsC = root.filePath(QStringLiteral("proj_c"));
    QVERIFY(QDir().mkpath(wsA));
    QVERIFY(QDir().mkpath(wsB));
    QVERIFY(QDir().mkpath(wsC));

    auto& cfg = ConfigManager::instance();
    QCOMPARE(cfg.openProjectWindowMode(), ConfigManager::OpenProjectWindowMode::Ask);

    MainWindow mw;
    QStringList launched;
    mw.setNewWindowLauncherForTesting([&](const QString& target) {
      launched.append(target);
      return true;
    });

    int promptCount = 0;
    OpenProjectWindowDialog::Choice nextChoice = OpenProjectWindowDialog::Choice::Cancel;
    bool nextDontAsk = false;
    mw.setOpenProjectWindowPromptForTesting([&](const QString&) {
      ++promptCount;
      return std::make_pair(static_cast<int>(nextChoice), nextDontAsk);
    });

    QVERIFY(mw.openWorkspaceWithWindowChoice(wsA));
    QCOMPARE(promptCount, 0);

    // Check "Do not ask again" + Cancel -> MUST NOT overwrite preference.
    nextChoice = OpenProjectWindowDialog::Choice::Cancel;
    nextDontAsk = true;
    QVERIFY(!mw.openWorkspaceWithWindowChoice(wsB));
    QCOMPARE(promptCount, 1);
    QCOMPARE(cfg.openProjectWindowMode(), ConfigManager::OpenProjectWindowMode::Ask);

    // Check "Do not ask again" + New Window -> persists "new_window"; opening wsC skips prompt!
    nextChoice = OpenProjectWindowDialog::Choice::NewWindow;
    nextDontAsk = true;
    QVERIFY(mw.openWorkspaceWithWindowChoice(wsB));
    QCOMPARE(promptCount, 2);
    QCOMPARE(cfg.openProjectWindowMode(), ConfigManager::OpenProjectWindowMode::NewWindow);
    QCOMPARE(launched, QStringList{canonDir(wsB)});

    QVERIFY(mw.openWorkspaceWithWindowChoice(wsC));
    QCOMPARE(promptCount, 2);  // No second prompt!
    QCOMPARE(launched, (QStringList{canonDir(wsB), canonDir(wsC)}));

    // Reset back to Ask via Preferences -> Behavior UI and verify Apply persists & Cancel discards.
    {
      PreferencesDialog prefs;
      auto* combo = prefs.findChild<QComboBox*>(QStringLiteral("openProjectWindowModeCombo"));
      QVERIFY(combo != nullptr);
      QVERIFY(!combo->accessibleName().trimmed().isEmpty());
      QCOMPARE(combo->currentData().toString(), QStringLiteral("new_window"));

      // Change to This Window and Cancel -> must stay new_window.
      combo->setCurrentIndex(combo->findData(QStringLiteral("this_window")));
      prefs.reject();
      QCOMPARE(cfg.openProjectWindowMode(), ConfigManager::OpenProjectWindowMode::NewWindow);
    }
    {
      PreferencesDialog prefs;
      auto* combo = prefs.findChild<QComboBox*>(QStringLiteral("openProjectWindowModeCombo"));
      QVERIFY(combo != nullptr);
      combo->setCurrentIndex(combo->findData(QStringLiteral("ask")));
      auto* box = prefs.findChild<QDialogButtonBox*>();
      QVERIFY(box != nullptr);
      box->button(QDialogButtonBox::Apply)->click();
      QCoreApplication::processEvents();
    }
    QCOMPARE(cfg.openProjectWindowMode(), ConfigManager::OpenProjectWindowMode::Ask);

    // Next open prompts again!
    nextChoice = OpenProjectWindowDialog::Choice::ThisWindow;
    nextDontAsk = false;
    QVERIFY(mw.openWorkspaceWithWindowChoice(wsC));
    QCOMPARE(promptCount, 3);
    QCOMPARE(mw.activeWorkspaceDirectory(), canonDir(wsC));
  }

  void siblingWindowAlreadyOpenRaisesInsteadOfPromptingAndConfigValidation() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString wsA = root.filePath(QStringLiteral("sib_a"));
    const QString wsB = root.filePath(QStringLiteral("sib_b"));
    QVERIFY(QDir().mkpath(wsA));
    QVERIFY(QDir().mkpath(wsB));

    MainWindow winA;
    MainWindow winB;
    QVERIFY(winA.switchWorkspaceDirectory(wsA));
    QVERIFY(winB.switchWorkspaceDirectory(wsB));

    int promptCount = 0;
    int launchCount = 0;
    winA.setOpenProjectWindowPromptForTesting([&](const QString&) {
      ++promptCount;
      return std::make_pair(static_cast<int>(OpenProjectWindowDialog::Choice::NewWindow), false);
    });
    winA.setNewWindowLauncherForTesting([&](const QString&) {
      ++launchCount;
      return true;
    });

    // Opening wsB from winA detects sibling winB already has wsB open -> activates sibling without prompting/spawning.
    bool openedElsewhere = false;
    QVERIFY(winA.openWorkspaceWithWindowChoice(wsB, QString(), &openedElsewhere));
    QVERIFY(openedElsewhere);
    QCOMPARE(promptCount, 0);
    QCOMPARE(launchCount, 0);
    QCOMPARE(winA.activeWorkspaceDirectory(), canonDir(wsA));

    // ConfigManager TOML round-trip + invalid value fallback to Ask.
    auto& cfg = ConfigManager::instance();
    cfg.setOpenProjectWindowMode(ConfigManager::OpenProjectWindowMode::ThisWindow);
    QVERIFY(cfg.reloadGlobalConfigStaged().ok);
    QCOMPARE(cfg.openProjectWindowMode(), ConfigManager::OpenProjectWindowMode::ThisWindow);

    QCOMPARE(ConfigManager::openProjectWindowModeFromString(QStringLiteral("bogus_mode")),
             ConfigManager::OpenProjectWindowMode::Ask);
    QFile f(cfg.configFilePath());
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("[workspace]\nopen_project_mode = \"invalid_garbage\"\n");
    f.close();
    QVERIFY(cfg.reloadGlobalConfigStaged().ok);
    QCOMPARE(cfg.openProjectWindowMode(), ConfigManager::OpenProjectWindowMode::Ask);
  }

 private:
  std::unique_ptr<QTemporaryDir> m_tmpDir;
  std::unique_ptr<ScopedEnvGuard> m_cfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCfgGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgStateGuard;
  std::unique_ptr<ScopedEnvGuard> m_xdgCacheGuard;
};

QTEST_MAIN(TestOpenProjectWindowChoice)
#include "test_open_project_window_choice.moc"
