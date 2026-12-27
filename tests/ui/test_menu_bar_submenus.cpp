/**
 * @file test_menu_bar_submenus.cpp
 * @brief Verifies menu-bar submenu hygiene (<=12 direct items, max depth 1,
 *        zero empty/singleton submenus), deduplication, Ctrl+Shift+R collision
 *        elimination, and recursive VCS submenu state refresh.
 */
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include "tests/ui/ScopedEnvGuard.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/mainwindow/MainWindow.hpp"

namespace {

int countVisibleDirectItems(const QMenu* menu) {
  int count = 0;
  for (QAction* act : menu->actions()) {
    if (!act || act->isSeparator() || !act->isVisible()) continue;
    ++count;
  }
  return count;
}

int maxSubmenuDepth(const QMenu* menu, int depth = 0) {
  int deepest = depth;
  for (QAction* act : menu->actions()) {
    if (!act || act->isSeparator() || !act->isVisible()) continue;
    if (QMenu* sub = act->menu()) {
      deepest = (std::max)(deepest, maxSubmenuDepth(sub, depth + 1));
    }
  }
  return deepest;
}

bool isDynamicEmptyPlaceholder(const QMenu* sub) {
  int visibleCount = 0;
  QAction* only = nullptr;
  for (QAction* act : sub->actions()) {
    if (!act || act->isSeparator() || !act->isVisible()) continue;
    ++visibleCount;
    only = act;
  }
  if (visibleCount != 1 || !only) return false;
  const QString obj = sub->objectName();
  const bool dynamicContainer = (obj == QLatin1String("menuRecentSessions") ||
                                 obj == QLatin1String("menuSessionSnapshots") ||
                                 obj == QLatin1String("menuToolsPlugins"));
  return dynamicContainer && !only->isEnabled();
}

QAction* findActionRecursive(const QMenu* menu, const QString& objectName) {
  if (!menu) return nullptr;
  for (QAction* act : menu->actions()) {
    if (!act || act->isSeparator()) continue;
    if (act->objectName() == objectName) return act;
    if (QMenu* sub = act->menu()) {
      if (QAction* found = findActionRecursive(sub, objectName)) return found;
    }
  }
  return nullptr;
}

QMenu* findTopLevelMenu(QMenuBar* bar, const QString& objectName) {
  if (!bar) return nullptr;
  for (QAction* act : bar->actions()) {
    if (act && act->menu() && act->menu()->objectName() == objectName) {
      return act->menu();
    }
  }
  return nullptr;
}

}  // namespace

class TestMenuBarSubmenus : public QObject {
  Q_OBJECT

 private slots:
  void testMenuBarHygieneDeduplicationShortcutsAndVcsRecursion() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid());
    QVERIFY(wsDir.isValid());
    const gridlock::ui_test::ScopedEnvGuard cfgGuard("GRIDLOCK_TEST_CONFIG_DIR",
                                                     cfgDir.path().toUtf8());

    // Create a minimal C++ file so &Refactor populates real C++ actions.
    const QString cppPath = wsDir.filePath(QStringLiteral("sample.cpp"));
    {
      QFile f(cppPath);
      QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
      f.write("struct Vec { int x; int y; };\nint add(int a, int b) { return a + b; }\n");
    }

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();
    (void)mw.switchWorkspaceDirectory(wsDir.path());
    if (auto* tabs = mw.editorTabManager()) {
      tabs->openFile(cppPath);
    }
    QApplication::processEvents();

    QMenuBar* bar = mw.menuBar();
    QVERIFY(bar != nullptr);

    const QStringList expectedMenus = {
        QStringLiteral("menuFile"),
        QStringLiteral("menuEdit"),
        QStringLiteral("menuRefactor"),
        QStringLiteral("menuView"),
        QStringLiteral("menuDebug"),
        QStringLiteral("vcsMenu"),
        QStringLiteral("menuTools"),
        QStringLiteral("menuWindow"),
        QStringLiteral("menuHelp"),
    };

    // Populate lazy top-level and child menus prior to audit.
    for (const QString& obj : expectedMenus) {
      QMenu* m = findTopLevelMenu(bar, obj);
      QVERIFY2(m != nullptr, qPrintable(QStringLiteral("Missing top-level menu %1").arg(obj)));
      emit m->aboutToShow();
      for (QAction* a : m->actions()) {
        if (a && a->menu()) emit a->menu()->aboutToShow();
      }
    }
    QApplication::processEvents();

    // 1. Menu-bar hygiene: <= 12 direct items, max depth <= 1, zero empty/singleton submenus.
    for (const QString& obj : expectedMenus) {
      QMenu* m = findTopLevelMenu(bar, obj);
      QVERIFY(m != nullptr);
      const int directCount = countVisibleDirectItems(m);
      QVERIFY2(directCount <= 12,
               qPrintable(QStringLiteral("Menu %1 (%2) has %3 direct items (limit <= 12)")
                              .arg(obj, m->title())
                              .arg(directCount)));
      const int depth = maxSubmenuDepth(m);
      QVERIFY2(depth <= 1,
               qPrintable(QStringLiteral("Menu %1 (%2) exceeds max nesting depth 1 (depth=%3)")
                              .arg(obj, m->title())
                              .arg(depth)));

      for (QAction* a : m->actions()) {
        if (!a || a->isSeparator() || !a->isVisible()) continue;
        QMenu* sub = a->menu();
        if (!sub) continue;
        const int subCount = countVisibleDirectItems(sub);
        QVERIFY2(subCount > 0,
                 qPrintable(QStringLiteral("Empty submenu %1 -> %2").arg(obj, sub->title())));
        if (!isDynamicEmptyPlaceholder(sub)) {
          QVERIFY2(subCount >= 2,
                   qPrintable(QStringLiteral("Singleton submenu %1 -> %2 (count=%3)")
                                  .arg(obj, sub->title())
                                  .arg(subCount)));
        }
        if (obj == QLatin1String("menuWindow")) {
          QVERIFY2(subCount <= 12,
                   qPrintable(QStringLiteral("Window submenu %1 has %2 items (limit <= 12)")
                                  .arg(sub->title())
                                  .arg(subCount)));
        }
      }
    }

    // 2. Deduplication: removed View/Window and File/VCS duplicates.
    QVERIFY2(mw.findChild<QAction*>(QStringLiteral("actionFileInitGitRepo")) == nullptr,
             "Duplicate actionFileInitGitRepo must be removed from File menu");
    QVERIFY2(mw.findChild<QAction*>(QStringLiteral("actionFileCloneGitRepo")) == nullptr,
             "Duplicate actionFileCloneGitRepo must be removed from File menu");
    QVERIFY2(mw.findChild<QAction*>(QStringLiteral("actionRedockAllFloatingPanels")) == nullptr,
             "Duplicate actionRedockAllFloatingPanels must be removed from View menu");
    QVERIFY2(mw.findChild<QAction*>(QStringLiteral("actionResetDefaultWindowLayout")) == nullptr,
             "Duplicate actionResetDefaultWindowLayout must be removed from View menu");

    // 3. Zero Ctrl+Shift+R collision across MainWindow actions.
    const QKeySequence ctrlShiftR(Qt::CTRL | Qt::SHIFT | Qt::Key_R);
    QStringList ctrlShiftRUsers;
    for (QAction* act : mw.findChildren<QAction*>()) {
      if (!act) continue;
      for (const QKeySequence& ks : act->shortcuts()) {
        if (ks == ctrlShiftR) {
          ctrlShiftRUsers.append(act->objectName().isEmpty() ? act->text() : act->objectName());
          break;
        }
      }
    }
    QVERIFY2(ctrlShiftRUsers.size() <= 1,
             qPrintable(QStringLiteral("Duplicate Ctrl+Shift+R bindings: [%1]")
                            .arg(ctrlShiftRUsers.join(QStringLiteral(", ")))));
    QVERIFY2(!ctrlShiftRUsers.contains(QStringLiteral("actionWindowRedockAllFloating")),
             "Redock All Floating Panes must not claim Ctrl+Shift+R");

    // 4. Zero dropped capabilities across all 7 refactored menus.
    auto* fileMenu = findTopLevelMenu(bar, QStringLiteral("menuFile"));
    auto* editMenu = findTopLevelMenu(bar, QStringLiteral("menuEdit"));
    auto* viewMenu = findTopLevelMenu(bar, QStringLiteral("menuView"));
    auto* debugMenu = findTopLevelMenu(bar, QStringLiteral("menuDebug"));
    auto* vcsMenu = findTopLevelMenu(bar, QStringLiteral("vcsMenu"));
    auto* toolsMenu = findTopLevelMenu(bar, QStringLiteral("menuTools"));
    auto* windowMenu = findTopLevelMenu(bar, QStringLiteral("menuWindow"));

    QVERIFY(findActionRecursive(fileMenu, QStringLiteral("file.new_project")) != nullptr);
    QVERIFY(findActionRecursive(fileMenu, QStringLiteral("actionSaveSession")) != nullptr);
    QVERIFY(findActionRecursive(fileMenu, QStringLiteral("actionOpenGlobalConfig")) != nullptr);
    QVERIFY(findActionRecursive(fileMenu, QStringLiteral("actionOpenWorkspaceConfig")) != nullptr);

    QVERIFY(findActionRecursive(editMenu, QStringLiteral("actionGoToDefinition")) != nullptr);
    QVERIFY(findActionRecursive(editMenu, QStringLiteral("actionFindReferences")) != nullptr);
    QVERIFY(findActionRecursive(editMenu, QStringLiteral("actionFormatDocument")) != nullptr);
    QVERIFY(findActionRecursive(editMenu, QStringLiteral("actionFormatSelection")) != nullptr);
    QVERIFY(findActionRecursive(editMenu, QStringLiteral("edit.revert_all_patches")) != nullptr);

    QVERIFY(findActionRecursive(viewMenu, QStringLiteral("actionCommandPalette")) != nullptr);
    QVERIFY(findActionRecursive(viewMenu, QStringLiteral("actionSplitEditorRight")) != nullptr);
    QVERIFY(findActionRecursive(viewMenu, QStringLiteral("view.toggle_disassembly_split")) != nullptr);
    QVERIFY(findActionRecursive(viewMenu, QStringLiteral("actionViewModeSource")) != nullptr);
    QVERIFY(findActionRecursive(viewMenu, QStringLiteral("actionToggleInlineRankLenses")) != nullptr);
    QVERIFY(findActionRecursive(viewMenu, QStringLiteral("actionToggleGitBlameGutter")) != nullptr);

    QVERIFY(findActionRecursive(debugMenu, QStringLiteral("actionAttachProcess")) != nullptr);
    QVERIFY(findActionRecursive(debugMenu, QStringLiteral("actionLaunchConfigurations")) != nullptr);
    QVERIFY(findActionRecursive(debugMenu, QStringLiteral("actionNextInstruction")) != nullptr);
    QVERIFY(findActionRecursive(debugMenu, QStringLiteral("actionRecordHistory")) != nullptr);
    QVERIFY(findActionRecursive(debugMenu, QStringLiteral("actionExecutionControlCenter")) != nullptr);
    QVERIFY(findActionRecursive(debugMenu, QStringLiteral("actionSignalsAndCatchpoints")) != nullptr);

    QVERIFY(findActionRecursive(toolsMenu, QStringLiteral("actionReconfigureBuildDir")) != nullptr);
    QVERIFY(findActionRecursive(toolsMenu, QStringLiteral("actionMakeAutotoolsManager")) != nullptr);
    QVERIFY(findActionRecursive(toolsMenu, QStringLiteral("actionRustOdinZigProject")) != nullptr);
    QVERIFY(findActionRecursive(toolsMenu, QStringLiteral("actionPointerGraphVisualizer")) != nullptr);
    QVERIFY(findActionRecursive(toolsMenu, QStringLiteral("actionExportSanitizedMiTrace")) != nullptr);

    QVERIFY(findActionRecursive(windowMenu, QStringLiteral("actionWindowRedockAllFloating")) != nullptr);
    QVERIFY(findActionRecursive(windowMenu, QStringLiteral("actionWindowResetLayout")) != nullptr);
    QVERIFY(findActionRecursive(windowMenu, QStringLiteral("actionWindowPerspectiveSource")) != nullptr);
    QVERIFY(findActionRecursive(windowMenu, QStringLiteral("actionWindowConfigurePanels")) != nullptr);
    QVERIFY(findActionRecursive(windowMenu, QStringLiteral("actionWindowPanel_debug.variables")) != nullptr);
    QVERIFY(findActionRecursive(windowMenu, QStringLiteral("actionWindowPanel_memory.view")) != nullptr);
    QVERIFY(findActionRecursive(windowMenu, QStringLiteral("actionWindowPanel_git.dock")) != nullptr);

    // 5. refreshVcsMenuActionStates() recurses into VC&S child submenus.
    QAction* initAct = findActionRecursive(vcsMenu, QStringLiteral("actionVcsInitRepo"));
    QAction* cloneAct = findActionRecursive(vcsMenu, QStringLiteral("actionVcsCloneRepo"));
    QAction* fetchAct = findActionRecursive(vcsMenu, QStringLiteral("actionVcsFetch"));
    QAction* stashAct = findActionRecursive(vcsMenu, QStringLiteral("actionVcsStashChanges"));
    QAction* bisectAct = findActionRecursive(vcsMenu, QStringLiteral("actionVcsStartBisect"));
    QAction* cleanAct = findActionRecursive(vcsMenu, QStringLiteral("actionVcsCleanPreview"));
    QAction* patchAct = findActionRecursive(vcsMenu, QStringLiteral("actionVcsPatchOps"));
    QVERIFY(initAct && cloneAct && fetchAct && stashAct && bisectAct && cleanAct && patchAct);

    // Non-repo workspace: Init enabled, repo-required actions disabled (including inside submenus).
    mw.refreshVcsMenuActionStates();
    QVERIFY(initAct->isEnabled());
    QVERIFY(!fetchAct->isEnabled());
    QVERIFY(!stashAct->isEnabled());
    QVERIFY(!bisectAct->isEnabled());
    QVERIFY(!cleanAct->isEnabled());
    QVERIFY(!patchAct->isEnabled());

    // Real git repo workspace: Init disabled, nested repo-required actions enabled.
    if (!QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
      QTemporaryDir repoDir;
      QVERIFY(repoDir.isValid());
      QProcess gitInit;
      gitInit.setWorkingDirectory(repoDir.path());
      gitInit.start(QStringLiteral("git"), {QStringLiteral("init"), QStringLiteral("-q")});
      QVERIFY(gitInit.waitForFinished(5000) && gitInit.exitCode() == 0);

      (void)mw.switchWorkspaceDirectory(repoDir.path());
      emit vcsMenu->aboutToShow();
      QVERIFY(!initAct->isEnabled());
      QVERIFY(fetchAct->isEnabled());
      QVERIFY(stashAct->isEnabled());
      QVERIFY(bisectAct->isEnabled());
      QVERIFY(cleanAct->isEnabled());
      QVERIFY(patchAct->isEnabled());
    }

    mw.close();
  }
};

QTEST_MAIN(TestMenuBarSubmenus)
#include "test_menu_bar_submenus.moc"
