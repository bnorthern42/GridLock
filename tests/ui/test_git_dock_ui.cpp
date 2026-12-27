/**
 * @file test_git_dock_ui.cpp
 * @brief Headless offscreen UI tests for GitDockWidget (Notes & Staging tabs) and GitBlameCommitCard note badge.
 */

#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/ui/dialogs/preferences/DocksPanelsSettingsPage.hpp"
#include "../../src/ui/dialogs/preferences/PreferencesDialog.hpp"
#include "../../src/ui/dialogs/search/CommandPaletteDialog.hpp"
#include "../../src/ui/docks/git/GitDockWidget.hpp"
#include "../../src/ui/docks/git/GitBisectTab.hpp"
#include "../../src/ui/docks/git/GitBranchesTagsRemotesTab.hpp"
#include "../../src/ui/docks/git/GitCommitGraphView.hpp"
#include "../../src/ui/docks/git/GitCommitInspectorWidget.hpp"
#include "../../src/ui/docks/git/GitHistoryBisectTab.hpp"
#include "../../src/ui/docks/git/GitNotesTab.hpp"
#include "../../src/ui/docks/git/GitPatchEmailDialog.hpp"
#include "../../src/ui/docks/git/GitPlumbingInspectorDialog.hpp"
#include "../../src/ui/docks/git/GitSetupConfigDialog.hpp"
#include "../../src/ui/docks/git/GitStagingTab.hpp"
#include "../../src/ui/docks/git/GitStashesTab.hpp"
#include "../../src/ui/docks/git/GitWorktreesMaintenanceTab.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/editor/GitGutterPopovers.hpp"
#include "../../src/ui/widgets/DocksAndPanelsGridWidget.hpp"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QToolButton>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

namespace {

bool runGit(const QString& dir, const QStringList& args, QString* out = nullptr) {
  QProcess p;
  p.setWorkingDirectory(dir);
  p.start(QStringLiteral("git"), args);
  if (!p.waitForFinished(10000)) return false;
  if (out) *out = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
  return p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

}  // namespace

class TestGitDockUi final : public QObject {
  Q_OBJECT

 private slots:
  void testEmptyStateThemeSwitchAndRealRepoTabs() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    gridlock::ui::GitDockWidget dock;
    dock.resize(900, 540);
    dock.show();
    QApplication::processEvents();

    QVERIFY(dock.contentStack() != nullptr);
    QVERIFY(dock.emptyStateView() != nullptr);
    QVERIFY(dock.tabWidget() != nullptr);
    QVERIFY(dock.stagingTab() != nullptr);
    QVERIFY(dock.stashesTab() != nullptr);
    QVERIFY(dock.graphView() != nullptr);
    QVERIFY(dock.reflogTab() != nullptr);
    QVERIFY(dock.bisectTab() != nullptr);
    QVERIFY(dock.branchesTab() != nullptr);
    QVERIFY(dock.worktreesTab() != nullptr);
    QVERIFY(dock.worktreesTab()->adminPanel() != nullptr);
    QVERIFY(dock.notesTab() != nullptr);

    // Initially no repo is open: EmptyStateItemView must be the active page, tables empty.
    QCOMPARE(dock.contentStack()->currentWidget(), static_cast<QWidget*>(dock.emptyStateView()));
    QCOMPARE(dock.emptyStateView()->count(), 0);
    QCOMPARE(dock.reflogTab()->historyTable()->rowCount(), 0);
    QCOMPARE(dock.reflogTab()->reflogTable()->rowCount(), 0);
    QCOMPARE(dock.stashesTab()->stashesTable()->rowCount(), 0);
    QCOMPARE(dock.worktreesTab()->worktreesTable()->rowCount(), 0);
    QCOMPARE(dock.worktreesTab()->submodulesTable()->rowCount(), 0);
    QCOMPARE(dock.branchesTab()->branchesTable()->rowCount(), 0);

    // Switch light and dark themes cleanly with zero crashes (transient, never persisting).
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString origTheme = tm.activeThemeId();
    tm.applyTheme(QStringLiteral("solarized_light"), false);
    QApplication::processEvents();
    tm.applyTheme(QStringLiteral("nord_dark"), false);
    QApplication::processEvents();
    if (!origTheme.isEmpty()) {
      tm.applyTheme(origTheme, false);
    }

    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) return;

    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QVERIFY(runGit(tmp.path(), {QStringLiteral("init")}));
    QVERIFY(runGit(tmp.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("ui@gridlock.local")}));
    QVERIFY(runGit(tmp.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("UI Tester")}));
    QVERIFY(runGit(tmp.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));
    {
      QFile f(QDir(tmp.path()).filePath(QStringLiteral("demo.txt")));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("hello\n");
      f.close();
    }
    QVERIFY(runGit(tmp.path(), {QStringLiteral("add"), QStringLiteral("demo.txt")}));
    QVERIFY(runGit(tmp.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")}));
    QString headHash;
    QVERIFY(runGit(tmp.path(), {QStringLiteral("rev-parse"), QStringLiteral("HEAD")}, &headHash));
    QVERIFY(runGit(tmp.path(), {QStringLiteral("notes"), QStringLiteral("add"), QStringLiteral("-m"),
                                QStringLiteral("Reviewed and verified"), headHash}));

    // Create a .git-blame-ignore-revs file to verify indicator detection.
    {
      QFile ign(QDir(tmp.path()).filePath(QStringLiteral(".git-blame-ignore-revs")));
      QVERIFY(ign.open(QIODevice::WriteOnly | QIODevice::Truncate));
      ign.write("# formatting commits\n");
      ign.close();
    }

    // Opening a valid Git repository switches to the 8-tab focused Git workbench view.
    dock.setRepositoryRoot(tmp.path());
    QCOMPARE(dock.contentStack()->currentWidget(), static_cast<QWidget*>(dock.tabWidget()));
    QCOMPARE(dock.tabWidget()->count(), 8);

    // Switch to Notes, Reflog, Worktrees, and Branches to verify lazy loads across focused tabs.
    QTimer waitTimer;
    waitTimer.setSingleShot(true);
    dock.openNotesTab();
    waitTimer.start(5000);
    while (waitTimer.isActive() && dock.notesTab()->notesTable()->rowCount() == 0) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    QCOMPARE(dock.notesTab()->notesTable()->rowCount(), 1);

    dock.openReflogTab();
    waitTimer.start(5000);
    while (waitTimer.isActive() &&
           (dock.reflogTab()->historyTable()->rowCount() == 0 ||
            dock.reflogTab()->reflogTable()->rowCount() == 0)) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    QVERIFY(dock.reflogTab()->historyTable()->rowCount() >= 1);
    QVERIFY(dock.reflogTab()->reflogTable()->rowCount() >= 1);

    dock.openWorktreesTab();
    waitTimer.start(5000);
    while (waitTimer.isActive() && dock.worktreesTab()->worktreesTable()->rowCount() == 0) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    QVERIFY(dock.worktreesTab()->worktreesTable()->rowCount() >= 1);
    QVERIFY(dock.worktreesTab()->blameIgnoreRevsLabel()->text().contains(QStringLiteral("Active")));

    dock.openBranchesTab();
    waitTimer.start(5000);
    while (waitTimer.isActive() && dock.branchesTab()->branchesTable()->rowCount() == 0) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    QVERIFY(dock.branchesTab()->branchesTable()->rowCount() >= 1);

    // Clearing repo root returns to empty state cleanly.
    dock.setRepositoryRoot(QString());
    QCOMPARE(dock.contentStack()->currentWidget(), static_cast<QWidget*>(dock.emptyStateView()));
    QCOMPARE(dock.reflogTab()->historyTable()->rowCount(), 0);
    QCOMPARE(dock.worktreesTab()->worktreesTable()->rowCount(), 0);
    QCOMPARE(dock.branchesTab()->branchesTable()->rowCount(), 0);
  }

  void testHistoryParserSignatureBadges() {
    const QString sample = QStringLiteral(
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\x1f"
        "aaaaaaa\x1f"
        "G\x1f"
        "Ada Lovelace\x1f"
        "Ada\x1f"
        "2026-12-20\x1f"
        "Signed commit\x1e"
        "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\x1f"
        "bbbbbbb\x1f"
        "N\x1f"
        "\x1f"
        "Bob\x1f"
        "2026-12-19\x1f"
        "Unsigned commit\x1e");
    const auto rows = gridlock::ui::GitHistoryBisectTab::parseHistoryLogOutput(sample);
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows[0].sigStatus, QLatin1Char('G'));
    QCOMPARE(rows[0].signer, QStringLiteral("Ada Lovelace"));
    QCOMPARE(rows[1].sigStatus, QLatin1Char('N'));
    QCOMPARE(rows[1].subject, QStringLiteral("Unsigned commit"));
  }

  void testMainWindowWiringAndCommandPaletteActions() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    gridlock::ui::MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    // View menu & Docks & Panels actions exist.
    QVERIFY(mw.findChild<QAction*>(QStringLiteral("actionViewGitPanel")) != nullptr);

    gridlock::ui::CommandPaletteDialog palette(&mw);
    palette.populateFromMainWindow(&mw);
    const auto& items = palette.allItems();

    const QStringList expectedCommands = {
        QStringLiteral("Git: Open Panel"),
        QStringLiteral("Git: Add Note"),
        QStringLiteral("Git: Start Bisect"),
        QStringLiteral("Git: Manage Worktrees"),
        QStringLiteral("Git: Branches, Tags & Remotes"),
        QStringLiteral("Git: Grep Repository"),
        QStringLiteral("Git: Show Reflog"),
        QStringLiteral("Git: Init Repository..."),
        QStringLiteral("Git: Clone Repository..."),
        QStringLiteral("Git: Config, Aliases & Diagnostics..."),
        QStringLiteral("Git: Patches & Email..."),
        QStringLiteral("Git: Plumbing Inspector"),
        QStringLiteral("Git: Run Command..."),
    };
    for (const QString& cmdTitle : expectedCommands) {
      bool found = false;
      for (const auto& item : items) {
        if (item.category == gridlock::ui::PaletteItem::Category::Action &&
            item.title == cmdTitle && item.callback) {
          found = true;
          if (!cmdTitle.endsWith(QStringLiteral("..."))) {
            item.callback();
            QApplication::processEvents();
          }
          break;
        }
      }
      QVERIFY2(found, qPrintable(QStringLiteral("Missing Command Palette action: %1").arg(cmdTitle)));
    }

    // VCS menu canonically exposes Init/Clone Repository (deduplicated from File menu) and GitSetupConfigDialog instantiates cleanly.
    QVERIFY(mw.findChild<QAction*>(QStringLiteral("actionVcsInitRepo")) != nullptr);
    QVERIFY(mw.findChild<QAction*>(QStringLiteral("actionVcsCloneRepo")) != nullptr);
    QVERIFY(mw.findChild<QAction*>(QStringLiteral("actionFileInitGitRepo")) == nullptr);
    QVERIFY(mw.findChild<QAction*>(QStringLiteral("actionFileCloneGitRepo")) == nullptr);
    gridlock::ui::GitSetupConfigDialog setupDlg(QString(), 0, &mw);
    QCOMPARE(setupDlg.tabWidget()->count(), 3);
    gridlock::ui::GitPatchEmailDialog patchDlg(QString(), 0, &mw);
    QCOMPARE(patchDlg.tabWidget()->count(), 3);
    QVERIFY(patchDlg.previewPane() != nullptr);
    gridlock::ui::GitPlumbingInspectorDialog plumbingDlg(QString(), 0, &mw);
    QCOMPARE(plumbingDlg.tabWidget()->count(), 2);
    QVERIFY(plumbingDlg.outputView() != nullptr);

    auto* gitDock = mw.gitDockWidget();
    QVERIFY(gitDock != nullptr);
    QCOMPARE(gitDock->tabWidget()->count(), 8);
    // Last invoked command was "Git: Show Reflog", which focuses the dedicated Reflog tab.
    QCOMPARE(gitDock->tabWidget()->currentWidget(), static_cast<QWidget*>(gitDock->reflogTab()));
  }

  void testPreferencesEnableGitDockPreservesSourcePerspectiveAndNoForkStorm() {
    QTemporaryDir cfgDir;
    QTemporaryDir repoDir;
    QVERIFY(cfgDir.isValid() && repoDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    if (!QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QVERIFY(runGit(repoDir.path(), {QStringLiteral("init")}));
      QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("ui@gridlock.local")}));
      QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("UI Tester")}));
      QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));
      QFile f(QDir(repoDir.path()).filePath(QStringLiteral("main.cpp")));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("int main() { return 0; }\n");
      f.close();
      QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("main.cpp")}));
      QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("seed")}));
    }

    // Seed a stale "debug" active layout profile in ConfigManager to mirror the real bug.
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();
    QVERIFY(cfg.setActiveLayoutProfile(QStringLiteral("debug")));

    gridlock::ui::MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    mw.setWorkspacePerspective(gridlock::ui::MainWindow::WorkspacePerspective::Source);
    (void)mw.switchWorkspaceDirectory(repoDir.path());
    mw.setBottomTabVisibleByName(QStringLiteral("GitDockWidget"), QStringLiteral("Git"), false);
    QApplication::processEvents();
    QCOMPARE(mw.workspacePerspectiveKind(), gridlock::ui::MainWindow::WorkspacePerspective::Source);

    gridlock::ui::PreferencesDialog prefs(&mw);
    auto* docksPage = prefs.docksPanelsPage();
    QVERIFY(docksPage != nullptr);
    docksPage->refreshProfilePreview();
    auto* grid = docksPage->gridWidget();
    QVERIFY(grid != nullptr);

    QToolButton* gitBtn = grid->buttonForActionName(QStringLiteral("actionPanelToggleGit"));
    QToolButton* varsBtn = grid->buttonForActionName(QStringLiteral("actionDockToggle_VariablesDock"));
    QToolButton* buildBtn = grid->buttonForActionName(QStringLiteral("actionPanelToggleBuildOutput"));
    QToolButton* termBtn = grid->buttonForActionName(QStringLiteral("actionPanelToggleTerminal"));
    QVERIFY(gitBtn && varsBtn && buildBtn && termBtn);
    QVERIFY2(!varsBtn->isChecked(), "Opening Preferences in Source perspective must not check Variables from stale Debug profile");
    QVERIFY2(buildBtn->isChecked(), "Opening Preferences in Source perspective must keep Build Output checked");
    QVERIFY2(termBtn->isChecked(), "Opening Preferences in Source perspective must keep Terminal checked");
    QVERIFY2(!gitBtn->isChecked(), "Git toggle should start unchecked after being hidden");

    // Enable Git dock via Preferences apply path.
    gitBtn->click();
    QVERIFY(gitBtn->isChecked());
    docksPage->applySettings();
    QApplication::processEvents();

    // 1. Perspective must remain Source, and Debug docks must remain closed.
    QCOMPARE(mw.workspacePerspectiveKind(), gridlock::ui::MainWindow::WorkspacePerspective::Source);
    if (auto* varsDock = mw.findChild<QDockWidget*>(QStringLiteral("VariablesDock"))) {
      QVERIFY2(!varsDock->isVisible(), "Enabling Git dock must not open VariablesDock");
    }
    if (auto* regsDock = mw.findChild<QDockWidget*>(QStringLiteral("RegisterViewDock"))) {
      QVERIFY2(!regsDock->isVisible(), "Enabling Git dock must not open RegisterViewDock");
    }
    if (auto* csDock = mw.findChild<QDockWidget*>(QStringLiteral("CallStackDock"))) {
      QVERIFY2(!csDock->isVisible(), "Enabling Git dock must not open CallStackDock");
    }
    if (auto* bpDock = mw.findChild<QDockWidget*>(QStringLiteral("BreakpointsDock"))) {
      QVERIFY2(!bpDock->isVisible(), "Enabling Git dock must not open BreakpointsDock");
    }

    // 2. Bottom tool window rail and sibling bottom docks remain intact and visible.
    auto* rail = mw.findChild<QWidget*>(QStringLiteral("bottomToolWindowRail"));
    auto* buildRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Build"));
    auto* termRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Terminal"));
    auto* docsRailBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomRailBtn_Docs"));
    QVERIFY(rail && !rail->isHidden());
    QVERIFY(buildRailBtn && !buildRailBtn->isHidden());
    QVERIFY(termRailBtn && !termRailBtn->isHidden());
    QVERIFY(docsRailBtn && !docsRailBtn->isHidden());

    // 3. Switch across all 8 Git tabs and confirm async refreshes settle cleanly with zero fork storm.
    auto* gitDock = mw.gitDockWidget();
    QVERIFY(gitDock != nullptr);
    gitDock->openChangesTab();
    gitDock->openStashesTab();
    gitDock->openGraphTab();
    gitDock->openReflogTab();
    gitDock->openBisectTab();
    gitDock->openBranchesTab();
    gitDock->openWorktreesTab();
    gitDock->openNotesTab();

    QTimer settleTimer;
    settleTimer.setSingleShot(true);
    settleTimer.start(3000);
    while (settleTimer.isActive()) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
      if (gitDock->notesTab()->notesService()->activeRequestCount() == 0 &&
          gitDock->stagingTab()->powerOps()->activeRequestCount() == 0 &&
          gitDock->stashesTab()->powerOps()->activeRequestCount() == 0 &&
          gitDock->bisectTab()->powerOps()->activeRequestCount() == 0 &&
          gitDock->branchesTab()->workflowService()->activeRequestCount() == 0 &&
          gitDock->reflogTab()->historyTable()->rowCount() >= 1 &&
          gitDock->worktreesTab()->worktreesTable()->rowCount() >= 1 &&
          gitDock->branchesTab()->branchesTable()->rowCount() >= 1) {
        break;
      }
    }
    // Pump 150ms more and assert zero runaway re-spawns occur.
    QTimer quietTimer;
    quietTimer.setSingleShot(true);
    quietTimer.start(150);
    while (quietTimer.isActive()) {
      QCoreApplication::processEvents(QEventLoop::AllEvents, 15);
    }
    QCOMPARE(gitDock->notesTab()->notesService()->activeRequestCount(), 0);
    QCOMPARE(gitDock->stagingTab()->powerOps()->activeRequestCount(), 0);
    QCOMPARE(gitDock->stashesTab()->powerOps()->activeRequestCount(), 0);
    QCOMPARE(gitDock->bisectTab()->powerOps()->activeRequestCount(), 0);
    QCOMPARE(gitDock->branchesTab()->workflowService()->activeRequestCount(), 0);
  }

  void testBlameCommitCardNoteBadgeAndClickSignal() {
    gridlock::ui::GitBlameCommitCard card;
    gridlock::core::git::GitBlameLine info;
    info.fullHash = QStringLiteral("0123456789abcdef0123456789abcdef01234567");
    info.shortHash = QStringLiteral("01234567");
    info.author = QStringLiteral("Grace Hopper");
    info.summary = QStringLiteral("Fix compiler pass");
    card.showCommit(info, QPoint(40, 40));
    QApplication::processEvents();

    QVERIFY(card.noteBadgeButton() != nullptr);
    QVERIFY(!card.noteBadgeButton()->isVisible());

    card.setCommitNotePreview(QStringLiteral("Benchmarked +12% throughput"));
    QApplication::processEvents();
    QVERIFY(card.noteBadgeButton()->isVisible());
    QVERIFY(card.noteBadgeButton()->toolTip().contains(QStringLiteral("Benchmarked +12% throughput")));

    QSignalSpy openSpy(&card, &gridlock::ui::GitBlameCommitCard::openCommitNoteRequested);
    card.noteBadgeButton()->click();
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(openSpy.first().at(0).toString(), info.fullHash);
  }

  void testTopLevelVcsMenuDropdownAndSeparators() {
    QTemporaryDir cfgDir;
    QTemporaryDir nonRepoDir;
    QTemporaryDir repoDir;
    QVERIFY(cfgDir.isValid() && nonRepoDir.isValid() && repoDir.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    if (!QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QVERIFY(runGit(repoDir.path(), {QStringLiteral("init")}));
    }

    gridlock::ui::MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    QMenuBar* mb = mw.menuBar();
    QVERIFY(mb != nullptr);
    QMenu* vcsMenu = nullptr;
    for (QAction* topAct : mb->actions()) {
      if (topAct && topAct->menu() && topAct->menu()->objectName() == QLatin1String("vcsMenu")) {
        vcsMenu = topAct->menu();
        break;
      }
    }
    QVERIFY2(vcsMenu != nullptr, "MainWindow::menuBar() must contain top-level vcsMenu");
    QCOMPARE(vcsMenu->title(), QStringLiteral("VC&S"));

    int separatorCount = 0;
    int directCount = 0;
    int leafActionCount = 0;
    for (QAction* act : vcsMenu->actions()) {
      QVERIFY(act != nullptr);
      if (act->isSeparator()) {
        ++separatorCount;
      } else {
        ++directCount;
        QVERIFY(!act->text().contains(QLatin1Char('_')));
        if (QMenu* sub = act->menu()) {
          for (QAction* subAct : sub->actions()) {
            if (!subAct || subAct->isSeparator()) continue;
            ++leafActionCount;
            QVERIFY(!subAct->text().contains(QLatin1Char('_')));
          }
        } else {
          ++leafActionCount;
        }
      }
    }
    QVERIFY2(separatorCount >= 2, "VCS menu must group top-level Git actions with horizontal separators");
    QVERIFY2(directCount <= 12, "VCS top-level menu must remain compact (<= 12 direct items)");
    QVERIFY2(leafActionCount >= 18, "VCS menu must expose grouped Git dock, setup, staging, branch, history, worktree, and plumbing actions");

    // Non-git workspace disables repo-dependent actions and enables Init Repository.
    (void)mw.switchWorkspaceDirectory(nonRepoDir.path());
    emit vcsMenu->aboutToShow();
    auto* openDockAct = mw.findChild<QAction*>(QStringLiteral("actionVcsOpenGitDock"));
    auto* initRepoAct = mw.findChild<QAction*>(QStringLiteral("actionVcsInitRepo"));
    auto* fetchAct = mw.findChild<QAction*>(QStringLiteral("actionVcsFetch"));
    auto* startBisectAct = mw.findChild<QAction*>(QStringLiteral("actionVcsStartBisect"));
    QVERIFY(openDockAct && initRepoAct && fetchAct && startBisectAct);
    QVERIFY(openDockAct->isEnabled());
    QVERIFY(initRepoAct->isVisible());
    QVERIFY(initRepoAct->isEnabled());
    QVERIFY(!fetchAct->isEnabled());
    QVERIFY(!startBisectAct->isEnabled());

    mw.openGitDock();
    auto* gitDock = mw.gitDockWidget();
    QVERIFY(gitDock != nullptr);
    auto* dockInitBtn = gitDock->findChild<QPushButton*>(QStringLiteral("gitEmptyInitRepoBtn"));
    QVERIFY(dockInitBtn != nullptr);
    QVERIFY(dockInitBtn->isEnabled());

    {
      gridlock::ui::GitSetupConfigDialog nonRepoSetupDlg(nonRepoDir.path());
      auto* dlgInitBtn = nonRepoSetupDlg.findChild<QPushButton*>(QStringLiteral("gitInitRunBtn"));
      QVERIFY(dlgInitBtn && dlgInitBtn->isEnabled());
    }

    // Git repository workspace enables repo-dependent actions (including inside submenus)
    // and greys out Init Repository in VCS -> Repository Setup (at repo root and nested subfolders).
    auto* fileMenu = mw.findChild<QMenu*>(QStringLiteral("menuFile"));
    QVERIFY(fileMenu != nullptr);
    QVERIFY(fileMenu->findChild<QAction*>(QStringLiteral("actionFileInitGitRepo")) == nullptr);

    if (!QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      (void)mw.switchWorkspaceDirectory(repoDir.path());
      emit vcsMenu->aboutToShow();
      QVERIFY(fetchAct->isEnabled());
      QVERIFY(startBisectAct->isEnabled());
      QVERIFY(initRepoAct->isVisible());
      QVERIFY(!initRepoAct->isEnabled());
      QVERIFY(initRepoAct->toolTip().contains(QStringLiteral("already exists"), Qt::CaseInsensitive));
      QVERIFY(!dockInitBtn->isEnabled());
      QVERIFY(dockInitBtn->toolTip().contains(QStringLiteral("already exists"), Qt::CaseInsensitive));

      // Nested subfolder inside the repo also greys out VCS -> Repository Setup -> Init Repository.
      const QString nestedDir = QDir(repoDir.path()).filePath(QStringLiteral("nested/sub"));
      QVERIFY(QDir().mkpath(nestedDir));
      (void)mw.switchWorkspaceDirectory(nestedDir);
      emit vcsMenu->aboutToShow();
      QVERIFY(!initRepoAct->isEnabled());
      QVERIFY(initRepoAct->toolTip().contains(QStringLiteral("already exists"), Qt::CaseInsensitive));

      gridlock::ui::GitSetupConfigDialog repoSetupDlg(repoDir.path());
      auto* dlgInitBtn = repoSetupDlg.findChild<QPushButton*>(QStringLiteral("gitInitRunBtn"));
      QVERIFY(dlgInitBtn && !dlgInitBtn->isEnabled());

      // Clone destination safety checks:
      // 1) Inside existing repo (root or nested non-existent subdir) -> conflict.
      const auto insideRootCheck =
          gridlock::ui::GitSetupConfigDialog::validateCloneDestination(repoDir.path());
      QVERIFY(insideRootCheck.hasConflict);
      QVERIFY(insideRootCheck.insideExistingRepo);
      QVERIFY(!insideRootCheck.existingRepoRoot.isEmpty());
      QVERIFY(!insideRootCheck.reason.isEmpty());

      const auto insideNestedNewCheck = gridlock::ui::GitSetupConfigDialog::validateCloneDestination(
          QDir(nestedDir).filePath(QStringLiteral("cloned_here")));
      QVERIFY(insideNestedNewCheck.hasConflict);
      QVERIFY(insideNestedNewCheck.insideExistingRepo);

      // 2) Existing non-empty directory outside any repo -> conflict.
      QFile seedFile(QDir(nonRepoDir.path()).filePath(QStringLiteral("existing.txt")));
      QVERIFY(seedFile.open(QIODevice::WriteOnly));
      seedFile.write("hello\n");
      seedFile.close();
      const auto nonEmptyCheck =
          gridlock::ui::GitSetupConfigDialog::validateCloneDestination(nonRepoDir.path());
      QVERIFY(nonEmptyCheck.hasConflict);
      QVERIFY(nonEmptyCheck.targetNonEmpty);
      QVERIFY(!nonEmptyCheck.insideExistingRepo);

      // 3) Clean empty directory or fresh non-existent directory outside any repo -> allowed.
      QTemporaryDir cleanEmptyDir;
      QVERIFY(cleanEmptyDir.isValid());
      const auto emptyCheck =
          gridlock::ui::GitSetupConfigDialog::validateCloneDestination(cleanEmptyDir.path());
      QVERIFY(!emptyCheck.hasConflict);
      const auto freshNewCheck = gridlock::ui::GitSetupConfigDialog::validateCloneDestination(
          QDir(cleanEmptyDir.path()).filePath(QStringLiteral("fresh_clone_target")));
      QVERIFY(!freshNewCheck.hasConflict);

      // Switching back to a non-Git folder re-enables Init Repository cleanly.
      (void)mw.switchWorkspaceDirectory(nonRepoDir.path());
      emit vcsMenu->aboutToShow();
      QVERIFY(initRepoAct->isVisible());
      QVERIFY(initRepoAct->isEnabled());
      QVERIFY(dockInitBtn->isEnabled());
    }
  }

  void testCommitGraphAndSplitInspectorOffscreenRender() {
    if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) QSKIP("git not available");

    QTemporaryDir cfgDir;
    QTemporaryDir repoDir;
    QTemporaryDir bareOrigin;
    QVERIFY(cfgDir.isValid() && repoDir.isValid() && bareOrigin.isValid());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    QVERIFY(runGit(bareOrigin.path(), {QStringLiteral("init"), QStringLiteral("--bare")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("graph@gridlock.local")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Graph Tester")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")}));

    auto writeF = [&](const QString& rel, const QByteArray& body) {
      QFile f(QDir(repoDir.path()).filePath(rel));
      if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
      return f.write(body) == body.size();
    };
    QVERIFY(writeF(QStringLiteral("solver.cpp"), "int step() {\n  return 1;\n}\n"));
    QVERIFY(writeF(QStringLiteral("legacy.txt"), "obsolete config\n"));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("solver.cpp"), QStringLiteral("legacy.txt")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("Initial linear base")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("tag"), QStringLiteral("v0.1.0")}));

    QVERIFY(writeF(QStringLiteral("solver.cpp"), "int step() {\n  return 2;\n}\n"));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-am"), QStringLiteral("Tune solver step count")}));

    QVERIFY(runGit(repoDir.path(), {QStringLiteral("checkout"), QStringLiteral("-b"), QStringLiteral("feat-graph")}));
    QVERIFY(writeF(QStringLiteral("solver.cpp"), "int step() {\n  return 42;\n}\n"));
    QVERIFY(writeF(QStringLiteral("kernel.hpp"), "#pragma once\ninline int kernel() { return 7; }\n"));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("rm"), QStringLiteral("legacy.txt")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("solver.cpp"), QStringLiteral("kernel.hpp")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("Add kernel, modify solver, remove legacy")}));

    QVERIFY(runGit(repoDir.path(), {QStringLiteral("checkout"), QStringLiteral("main")}));
    QVERIFY(writeF(QStringLiteral("README.md"), "# Demo Repo\nLine 2\n"));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("README.md")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("Document build workflow")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("merge"), QStringLiteral("--no-ff"),
                                    QStringLiteral("feat-graph"), QStringLiteral("-m"), QStringLiteral("Merge branch feat-graph into main")}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("remote"), QStringLiteral("add"),
                                    QStringLiteral("origin"), bareOrigin.path()}));
    QVERIFY(runGit(repoDir.path(), {QStringLiteral("push"), QStringLiteral("origin"), QStringLiteral("main")}));

    gridlock::ui::MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();
    mw.setWorkspacePerspective(gridlock::ui::MainWindow::WorkspacePerspective::Source);
    (void)mw.switchWorkspaceDirectory(repoDir.path());
    mw.openGitDock(2);
    QApplication::processEvents();

    auto* gitDock = mw.gitDockWidget();
    QVERIFY(gitDock != nullptr);
    auto* graphView = gitDock->graphView();
    QVERIFY(graphView != nullptr);
    auto* inspector = graphView->inspector();
    QVERIFY(inspector != nullptr);

    QTRY_VERIFY_WITH_TIMEOUT(graphView->model()->rowCount() >= 5, 5000);
    QVERIFY(graphView->model()->maxLanes() >= 2);
    QTRY_VERIFY_WITH_TIMEOUT(inspector->filesList()->count() >= 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!inspector->summaryLabel()->text().isEmpty(), 5000);

    // Toggle Info metadata pane and verify offscreen painting in both Dark and Light themes.
    inspector->infoToggleButton()->click();
    QVERIFY(inspector->metadataPane()->isVisible());

    auto& tm = gridlock::core::ThemeManager::instance();
    const QString origTheme = tm.activeThemeId();
    const QPixmap darkSnap = graphView->grab();
    QVERIFY(!darkSnap.isNull());
    tm.applyTheme(QStringLiteral("solarized_light"), false);
    QApplication::processEvents();
    const QPixmap lightSnap = graphView->grab();
    QVERIFY(!lightSnap.isNull());
    if (!origTheme.isEmpty()) tm.applyTheme(origTheme, false);

    // Optional visual verification capture when GRIDLOCK_GIT_GRAPH_SNAPSHOT_DIR is provided.
    const QString snapDir = qEnvironmentVariable("GRIDLOCK_GIT_GRAPH_SNAPSHOT_DIR").trimmed();
    if (!snapDir.isEmpty()) {
      QDir().mkpath(snapDir);
      gridlock::ui::GitCommitGraphView snapView;
      snapView.setRepositoryRoot(repoDir.path(), true);
      snapView.resize(1280, 720);
      snapView.show();
      QTRY_VERIFY_WITH_TIMEOUT(snapView.model()->rowCount() >= 5, 5000);
      // Select the multi-file M/A/D commit (feat-graph) so badges and unified diff are showcased.
      int targetRow = 0;
      for (int r = 0; r < snapView.model()->rowCount(); ++r) {
        if (const auto* c = snapView.model()->commitAt(r);
            c && c->subject.contains(QStringLiteral("Add kernel"))) {
          targetRow = r;
          break;
        }
      }
      snapView.tableView()->selectRow(targetRow);
      QTRY_VERIFY_WITH_TIMEOUT(snapView.inspector()->filesList()->count() >= 4, 5000);
      QTRY_VERIFY_WITH_TIMEOUT(
          snapView.inspector()->diffView()->toPlainText().contains(QStringLiteral("@@")), 5000);

      tm.applyTheme(QStringLiteral("nord_dark"), false);
      snapView.reloadStyle();
      QApplication::processEvents();
      QVERIFY(snapView.grab().save(QDir(snapDir).filePath(QStringLiteral("git_graph_dark_1280x720.png"))));

      tm.applyTheme(QStringLiteral("solarized_light"), false);
      snapView.reloadStyle();
      QApplication::processEvents();
      QVERIFY(snapView.grab().save(QDir(snapDir).filePath(QStringLiteral("git_graph_light_1280x720.png"))));

      tm.applyTheme(QStringLiteral("nord_dark"), false);
      snapView.reloadStyle();
      snapView.resize(1000, 520);
      QApplication::processEvents();
      QVERIFY(snapView.grab().save(QDir(snapDir).filePath(QStringLiteral("git_graph_dark_compact.png"))));

      if (!origTheme.isEmpty()) tm.applyTheme(origTheme, false);
    }

    // Active perspective must remain Source.
    QCOMPARE(mw.workspacePerspectiveKind(), gridlock::ui::MainWindow::WorkspacePerspective::Source);
  }

  void testGitDialogsQssAndProcessTeardownWarnings() {
    static QStringList s_capturedWarnings;
    s_capturedWarnings.clear();
    static QtMessageHandler s_prevHandler = nullptr;
    s_prevHandler = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
      if (type == QtWarningMsg || type == QtCriticalMsg) {
        s_capturedWarnings.append(msg);
      }
      if (s_prevHandler) s_prevHandler(type, ctx, msg);
    });
    auto restoreMsgHandler = qScopeGuard([]() {
      qInstallMessageHandler(s_prevHandler);
      s_prevHandler = nullptr;
    });

    QTemporaryDir repoDir;
    QVERIFY(repoDir.isValid());
    const bool hasGit = !QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty();
    if (hasGit) {
      QVERIFY(runGit(repoDir.path(), {QStringLiteral("init")}));
      QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Tester")}));
      QVERIFY(runGit(repoDir.path(), {QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@gridlock.local")}));
      QFile f(QDir(repoDir.path()).filePath(QStringLiteral("a.txt")));
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("hello\n");
      f.close();
      QVERIFY(runGit(repoDir.path(), {QStringLiteral("add"), QStringLiteral("a.txt")}));
      QVERIFY(runGit(repoDir.path(), {QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("init")}));
    }

    // 1. Constructing GitPlumbingInspectorDialog & GitPatchEmailDialog must have zero unreplaced %N tokens
    //    and emit zero QString::arg warnings.
    {
      gridlock::ui::GitPlumbingInspectorDialog plumbingDlg(repoDir.path());
      gridlock::ui::GitPatchEmailDialog patchDlg(repoDir.path());
      plumbingDlg.reloadStyle();
      patchDlg.reloadStyle();

      const QRegularExpression unreplacedRe(QStringLiteral("%[0-9]+"));
      QVERIFY2(!unreplacedRe.match(plumbingDlg.styleSheet()).hasMatch(),
               qPrintable(QStringLiteral("Unreplaced placeholder in GitPlumbingInspectorDialog QSS: %1")
                              .arg(plumbingDlg.styleSheet())));
      QVERIFY2(!unreplacedRe.match(patchDlg.styleSheet()).hasMatch(),
               qPrintable(QStringLiteral("Unreplaced placeholder in GitPatchEmailDialog QSS: %1")
                              .arg(patchDlg.styleSheet())));
    }

    // 2. Destroying GitDockWidget and Git services while git processes are actively running
    //    must reap cleanly with zero "QProcess: Destroyed while process" warnings.
    if (hasGit) {
      auto dock = std::make_unique<gridlock::ui::GitDockWidget>();
      dock->setRepositoryRoot(repoDir.path());
      dock->openChangesTab();
      dock->openStashesTab();
      dock->openGraphTab();
      dock->openReflogTab();
      dock->openBisectTab();
      dock->openBranchesTab();
      dock->openWorktreesTab();
      dock->openNotesTab();
      if (dock->graphView()) dock->graphView()->refresh();
      if (dock->stagingTab()) dock->stagingTab()->refreshAll();
      if (dock->stashesTab()) dock->stashesTab()->refresh();
      if (dock->reflogTab()) dock->reflogTab()->refresh();
      if (dock->bisectTab()) dock->bisectTab()->refresh();
      if (dock->notesTab()) dock->notesTab()->refreshAll();
      if (dock->branchesTab()) dock->branchesTab()->refresh();
      // Destroy immediately while async git processes are in flight.
      dock.reset();
      QCoreApplication::processEvents();
    }

    // 3. GitCommitGraphView refresh button disables when empty and enables when a repo is set.
    {
      gridlock::ui::GitCommitGraphView graphView;
      auto* refreshBtn = graphView.findChild<QPushButton*>(QStringLiteral("gitCommitGraphRefreshBtn"));
      QVERIFY(refreshBtn != nullptr);
      QVERIFY(!refreshBtn->isEnabled());
      graphView.setRepositoryRoot(repoDir.path(), false);
      QVERIFY(refreshBtn->isEnabled());
      graphView.setRepositoryRoot(QString(), false);
      QVERIFY(!refreshBtn->isEnabled());
    }

    // 4. GitPatchEmailDialog & GitPlumbingInspectorDialog disable repo-dependent actions when repoRoot is empty.
    {
      gridlock::ui::GitPatchEmailDialog emptyPatchDlg(QString(), 0);
      auto* applyBtn = emptyPatchDlg.findChild<QPushButton*>(QStringLiteral("gitPatchApplyBtn"));
      auto* fmtBtn = emptyPatchDlg.findChild<QPushButton*>(QStringLiteral("gitPatchFormatBtn"));
      QVERIFY(applyBtn && !applyBtn->isEnabled());
      QVERIFY(fmtBtn && !fmtBtn->isEnabled());
      QVERIFY(applyBtn->toolTip().contains(QStringLiteral("Git repository"), Qt::CaseInsensitive));

      gridlock::ui::GitPlumbingInspectorDialog emptyPlumbingDlg(QString(), 0);
      auto* runBtn = emptyPlumbingDlg.findChild<QPushButton*>(QStringLiteral("gitPlumbingRunBtn"));
      QVERIFY(runBtn && !runBtn->isEnabled());
      emptyPlumbingDlg.setRepositoryRoot(repoDir.path());
      QVERIFY(runBtn->isEnabled());
    }

    // 5. GitHunkPopover rendered title contains zero em-dashes.
    {
      gridlock::ui::GitHunkPopover popover;
      gridlock::core::git::GitDiffHunk hunk;
      hunk.kind = gridlock::core::git::GitDiffKind::Modified;
      hunk.startLine = 42;
      hunk.oldLines = {QStringLiteral("int x = 1;")};
      popover.showHunk(hunk, QPoint(40, 40));
      for (QLabel* lbl : popover.findChildren<QLabel*>()) {
        QVERIFY2(!lbl->text().contains(QChar(0x2014)),
                 qPrintable(QStringLiteral("Found em-dash in GitHunkPopover label: %1").arg(lbl->text())));
      }
      popover.hide();
    }

    // 6. Destroying MainWindow while a VCS menu async git process is in flight reaps cleanly.
    if (hasGit) {
      QTemporaryDir cfgDir;
      QVERIFY(cfgDir.isValid());
      qputenv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());
      auto mw = std::make_unique<gridlock::ui::MainWindow>();
      (void)mw->switchWorkspaceDirectory(repoDir.path());
      if (auto* cleanAct = mw->findChild<QAction*>(QStringLiteral("actionVcsCleanPreview"))) {
        cleanAct->trigger();
        // Second immediate trigger must be ignored cleanly by overlap guard.
        cleanAct->trigger();
      }
      mw.reset();
      QCoreApplication::processEvents();
    }

    for (const QString& w : s_capturedWarnings) {
      QVERIFY2(!w.contains(QStringLiteral("QString::arg"), Qt::CaseInsensitive),
               qPrintable(QStringLiteral("Unexpected QString::arg warning: %1").arg(w)));
      QVERIFY2(!w.contains(QStringLiteral("QProcess: Destroyed while process"), Qt::CaseInsensitive),
               qPrintable(QStringLiteral("Unexpected QProcess teardown warning: %1").arg(w)));
    }
  }
};

QTEST_MAIN(TestGitDockUi)
#include "test_git_dock_ui.moc"
