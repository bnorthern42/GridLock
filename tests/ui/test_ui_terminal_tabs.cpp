/**
 * @file test_ui_terminal_tabs.cpp
 * @brief Headless QTest coverage for multi-tab TerminalSessionContainer lifecycle, routing, and theming.
 */

#include "test_ui.hpp"

#include <memory>

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>

#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/docks/TerminalDockWidget.hpp"
#include "ui/docks/TerminalSessionContainer.hpp"
#include "ui/mainwindow/MainWindow.hpp"

void TestMainWindowUI::testMultiTabTerminalCreateSwitchRenameAndClose() {
  auto& tm = gridlock::core::managers::ThemeManager::instance();
  const QString origTheme = tm.activeThemeId();

  auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900);
  mw.show();
  QApplication::processEvents();

  auto* container = mw.terminalSessionContainer();
  QVERIFY2(container != nullptr, "MainWindow must host a TerminalSessionContainer in the Terminal dock");
  auto* tabWidget = container->findChild<QTabWidget*>(QStringLiteral("terminalTabWidget"));
  auto* newTabBtn = container->findChild<QToolButton*>(QStringLiteral("terminalNewTabBtn"));
  QVERIFY(tabWidget != nullptr);
  QVERIFY(newTabBtn != nullptr);
  QVERIFY(tabWidget->tabsClosable());
  QVERIFY(tabWidget->isMovable());
  QVERIFY(tabWidget->documentMode());

  // 1. Initial boot creates 1 default terminal tab ("Terminal 1") with deferred shell startup preserved.
  QCOMPARE(container->sessionCount(), 1);
  QCOMPARE(tabWidget->tabText(0), QStringLiteral("Terminal 1"));
  gridlock::ui::TerminalDockWidget* tab0 = container->activeTerminal();
  QVERIFY(tab0 != nullptr);
  QVERIFY2(!tab0->isShellStarted(), "Deferred shell start must be preserved until Terminal tab is activated");

  // Switch workspace directory and verify new tabs inherit active working directory.
  QTemporaryDir wsDir(QDir::tempPath() + QStringLiteral("/gridlock_term_tabs_XXXXXX"));
  QVERIFY(wsDir.isValid());
  const QString expectedDir = QDir(wsDir.path()).canonicalPath();
  container->setWorkingDirectory(expectedDir);
  QCOMPARE(QDir(tab0->workingDirectory()).canonicalPath(), expectedDir);

  // 2. Clicking '+' adds a second independent TerminalDockWidget ("Terminal 2"), focuses it, and inherits cwd.
  newTabBtn->click();
  QApplication::processEvents();
  QCOMPARE(container->sessionCount(), 2);
  QCOMPARE(tabWidget->currentIndex(), 1);
  QCOMPARE(tabWidget->tabText(1), QStringLiteral("Terminal 2"));
  gridlock::ui::TerminalDockWidget* tab1 = container->activeTerminal();
  QVERIFY(tab1 != nullptr && tab1 != tab0);
  QCOMPARE(QDir(tab1->workingDirectory()).canonicalPath(), expectedDir);

  // Also test createSession() directly.
  gridlock::ui::TerminalDockWidget* tab2 = container->createSession();
  QVERIFY(tab2 != nullptr && tab2 != tab0 && tab2 != tab1);
  QCOMPARE(container->sessionCount(), 3);
  QCOMPARE(tabWidget->currentIndex(), 2);
  QCOMPARE(tabWidget->tabText(2), QStringLiteral("Terminal 3"));

  // 3. Switching tabs routes activeTerminal(), sendCommand(), and clearTerminal() only to the selected tab.
  tabWidget->setCurrentIndex(0);
  QApplication::processEvents();
  QCOMPARE(container->activeTerminal(), tab0);
  container->sendCommand(QStringLiteral("echo alpha_tab0"));
  QCOMPARE(tab0->lastSentCommand(), QStringLiteral("echo alpha_tab0"));
  QVERIFY(tab1->lastSentCommand().isEmpty());

  tabWidget->setCurrentIndex(1);
  QApplication::processEvents();
  QCOMPARE(container->activeTerminal(), tab1);
  container->sendCommand(QStringLiteral("echo beta_tab1"));
  QCOMPARE(tab1->lastSentCommand(), QStringLiteral("echo beta_tab1"));
  QCOMPARE(tab0->lastSentCommand(), QStringLiteral("echo alpha_tab0"));
  container->clearTerminal();
  QApplication::processEvents();
  QCOMPARE(tab0->lastSentCommand(), QStringLiteral("echo alpha_tab0"));

  // 4. Renaming updates tab label and ignores empty/whitespace-only names; context menu exposes expected actions.
  QVERIFY(container->renameSession(1, QStringLiteral("Intel MPI")));
  QCOMPARE(tabWidget->tabText(1), QStringLiteral("Intel MPI"));
  QVERIFY(!container->renameSession(1, QStringLiteral("   \t  ")));
  QCOMPARE(tabWidget->tabText(1), QStringLiteral("Intel MPI"));

  {
    std::unique_ptr<QMenu> tabMenu(container->createTabContextMenu(1, container));
    QVERIFY(tabMenu != nullptr);
    QStringList actionTexts;
    for (QAction* act : tabMenu->actions()) {
      if (act && !act->isSeparator()) actionTexts.append(act->text());
    }
    QVERIFY(actionTexts.contains(QStringLiteral("New Tab")));
    QVERIFY(actionTexts.contains(QStringLiteral("Rename Tab...")));
    QVERIFY(actionTexts.contains(QStringLiteral("Close Tab")));
    QVERIFY(actionTexts.contains(QStringLiteral("Close Other Tabs")));
  }

  // 5. Closing a non-final tab destroys its TerminalDockWidget cleanly; closing last tab resets to a fresh Terminal 1.
  QPointer<gridlock::ui::TerminalDockWidget> guardedTab2(tab2);
  container->closeSession(2);
  QApplication::processEvents();
  QCOMPARE(container->sessionCount(), 2);
  QVERIFY(guardedTab2.isNull());

  QPointer<gridlock::ui::TerminalDockWidget> guardedTab1(tab1);
  container->closeSession(1);
  QApplication::processEvents();
  QCOMPARE(container->sessionCount(), 1);
  QVERIFY(guardedTab1.isNull());

  // Closing the last remaining tab replaces it with a fresh "Terminal 1" session so dock is never empty.
  QPointer<gridlock::ui::TerminalDockWidget> guardedTab0(tab0);
  container->closeSession(0);
  QApplication::processEvents();
  QCOMPARE(container->sessionCount(), 1);
  QVERIFY(guardedTab0.isNull());
  QVERIFY(container->activeTerminal() != nullptr);
  QCOMPARE(tabWidget->tabText(0), QStringLiteral("Terminal 1"));

  // 6. reloadStyle() propagates active ThemeManager palette changes across all open terminal tabs.
  gridlock::tests::releaseSharedMainWindow();
  gridlock::ui::TerminalSessionContainer standaloneContainer;
  standaloneContainer.createSession(QStringLiteral("Build Monitor"));
  QApplication::processEvents();
  QCOMPARE(standaloneContainer.sessionCount(), 2);
  auto* standaloneTabs = standaloneContainer.findChild<QTabWidget*>(QStringLiteral("terminalTabWidget"));
  QVERIFY(standaloneTabs != nullptr);

  tm.applyTheme(QStringLiteral("catppuccin_latte"), false);
  standaloneContainer.reloadStyle();
  QApplication::processEvents();
  const QString lightBg = tm.activePalette().canvasHex;
  QVERIFY(standaloneContainer.styleSheet().contains(lightBg, Qt::CaseInsensitive));
  for (int i = 0; i < standaloneContainer.sessionCount(); ++i) {
    auto* sess = qobject_cast<gridlock::ui::TerminalDockWidget*>(standaloneTabs->widget(i));
    QVERIFY(sess != nullptr);
    QVERIFY(!sess->colorScheme().isEmpty());
  }

  tm.applyTheme(origTheme, false);
  standaloneContainer.reloadStyle();

  // 7. Terminal shell preference persistence across simulated restart (zsh and /usr/bin/zsh).
  {
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadPrevCfg = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
    const QByteArray prevCfg = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
    auto restoreCfg = qScopeGuard([hadPrevCfg, prevCfg]() {
      if (hadPrevCfg) qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevCfg);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      gridlock::core::ConfigManager::instance().loadConfig();
    });

    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();

    const QString systemZsh = QStandardPaths::findExecutable(QStringLiteral("zsh"));
    const QStringList shellCases = {QStringLiteral("zsh"), QStringLiteral("/usr/bin/zsh")};
    for (const QString& targetShell : shellCases) {
      {
        gridlock::ui::PreferencesDialog prefs;
        auto* shellEdit = prefs.findChild<QLineEdit*>(QStringLiteral("terminalShellPathEdit"));
        QVERIFY(shellEdit != nullptr);
        shellEdit->setText(targetShell);
        prefs.apply();
      }

      // Simulate restart by reloading ConfigManager from disk into a fresh PreferencesDialog
      // and a fresh TerminalSessionContainer.
      cfg.loadConfig();
      QCOMPARE(cfg.terminalSettings().shellPath, targetShell);

      {
        gridlock::ui::PreferencesDialog reopened;
        auto* shellEdit = reopened.findChild<QLineEdit*>(QStringLiteral("terminalShellPathEdit"));
        QVERIFY(shellEdit != nullptr);
        QCOMPARE(shellEdit->text(), targetShell);
      }

      gridlock::ui::TerminalSessionContainer reloadedTerm;
      if (!systemZsh.isEmpty()) {
        QVERIFY2(reloadedTerm.shellProgram().endsWith(QStringLiteral("/zsh")),
                 qPrintable(QStringLiteral("Expected resolved zsh shell for '%1', got '%2'")
                                .arg(targetShell, reloadedTerm.shellProgram())));
        QVERIFY2(reloadedTerm.shellProgram() != QStringLiteral("/bin/sh"),
                 "Configured zsh shell must never fall back to /bin/sh");
      }
      reloadedTerm.shutdownTerminalSession();
    }

    // When zsh is installed on the host, verify TerminalSessionContainer actually spawns a live zsh PTY.
    if (!systemZsh.isEmpty()) {
      cfg.saveTerminalSettings({QStringLiteral("zsh"), QStringLiteral("Monospace"), 11});
      cfg.loadConfig();
      gridlock::ui::TerminalSessionContainer liveZshTerm;
      liveZshTerm.ensureShellStarted();
      QApplication::processEvents();
      const int pid = liveZshTerm.shellPid();
      if (pid > 0) {
        QFile commFile(QStringLiteral("/proc/%1/comm").arg(pid));
        if (commFile.open(QIODevice::ReadOnly)) {
          const QString comm = QString::fromUtf8(commFile.readAll()).trimmed();
          QCOMPARE(comm, QStringLiteral("zsh"));
        }
      }
      liveZshTerm.shutdownTerminalSession();
    }
  }
}
