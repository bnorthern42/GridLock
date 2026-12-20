/**
 * @file test_git_detachable_panes.cpp
 * @brief Headless UI and Lua tests for left-aligned Pop Out / Redock controls, movable Git panes
 *        (Bottom, Left, Right, Floating), automatic redock-on-close, and `gl.layout.*` Lua API.
 */

#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/loader/PluginManager.hpp"
#include "ui/docks/git/DetachablePaneHost.hpp"
#include "ui/docks/git/GitCommitGraphView.hpp"
#include "ui/docks/git/GitCommitInspectorWidget.hpp"
#include "ui/docks/git/GitDockWidget.hpp"
#include "ui/docks/git/GitHistoryBisectTab.hpp"
#include "ui/docks/git/GitPaneLayoutController.hpp"
#include "ui/mainwindow/MainWindow.hpp"

#include <QApplication>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QSplitter>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>

#ifndef GRIDLOCK_LUA_PLUGIN_SO
#define GRIDLOCK_LUA_PLUGIN_SO ""
#endif

namespace {

struct ScopedEnvGuard {
  QByteArray key;
  QByteArray prev;
  bool hadPrev = false;

  ScopedEnvGuard(const char* k, const QByteArray& val) : key(k) {
    hadPrev = qEnvironmentVariableIsSet(k);
    if (hadPrev) prev = qgetenv(k);
    qputenv(k, val);
  }
  ~ScopedEnvGuard() {
    if (hadPrev) qputenv(key.constData(), prev);
    else qunsetenv(key.constData());
  }
};

bool writeTextFile(const QString& path, const QByteArray& content) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
  return f.write(content) == content.size();
}

}  // namespace

class TestGitDetachablePanes final : public QObject {
  Q_OBJECT

 private slots:
  void testLeftSidePopOutButtonsAndPlacement() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    gridlock::ui::GitDockWidget dock;
    dock.resize(1000, 600);
    dock.show();
    QApplication::processEvents();

    // 1. GitDockWidget Pop Out button sits in TopLeftCorner of tab bar.
    QWidget* leftCorner = dock.tabWidget()->cornerWidget(Qt::TopLeftCorner);
    QVERIFY(leftCorner != nullptr);
    QVERIFY(dock.popOutButton() != nullptr);
    QVERIFY(leftCorner->isAncestorOf(dock.popOutButton()));
    QCOMPARE(dock.popOutButton()->toolTip(), QStringLiteral("Pop Out"));

    // 2. Commit Graph Pop Out button sits at index 0 (far left) of header bar.
    dock.openHistoryTab();
    QApplication::processEvents();
    auto* graphView = dock.historyTab()->graphView();
    QVERIFY(graphView != nullptr);
    QVERIFY(graphView->headerBar() != nullptr);
    QVERIFY(graphView->popOutButton() != nullptr);
    auto* graphLay = qobject_cast<QHBoxLayout*>(graphView->headerBar()->layout());
    QVERIFY(graphLay != nullptr);
    QCOMPARE(graphLay->indexOf(graphView->popOutButton()), 0);
    auto* filterEdit = graphView->findChild<QLineEdit*>(QStringLiteral("gitCommitGraphFilterEdit"));
    QVERIFY(filterEdit != nullptr);
    QVERIFY2(graphView->popOutButton()->geometry().left() <= filterEdit->geometry().left(),
             "Commit Graph Pop Out button must sit on the left side of the header bar");
    QCOMPARE(graphView->popOutButton()->toolTip(), QStringLiteral("Pop Out"));

    // 3. Diff / Commit Inspector Pop Out button sits at index 0 (far left) of summary bar.
    auto* inspector = graphView->inspector();
    QVERIFY(inspector != nullptr);
    QVERIFY(inspector->summaryBar() != nullptr);
    QVERIFY(inspector->popOutButton() != nullptr);
    auto* sumLay = qobject_cast<QHBoxLayout*>(inspector->summaryBar()->layout());
    QVERIFY(sumLay != nullptr);
    QCOMPARE(sumLay->indexOf(inspector->popOutButton()), 0);
    QVERIFY2(inspector->popOutButton()->geometry().left() <=
                 inspector->summaryLabel()->geometry().left(),
             "Commit Inspector Pop Out button must sit on the left side of the summary bar");
    QCOMPARE(inspector->popOutButton()->toolTip(), QStringLiteral("Pop Out"));
  }

  void testPopOutCloseRedockAndDockAreaMovement() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    gridlock::ui::MainWindow mw;
    mw.resize(1280, 800);
    mw.show();
    QApplication::processEvents();

    mw.setWorkspacePerspective(gridlock::ui::MainWindow::WorkspacePerspective::Source);
    auto* gitDock = mw.gitDockWidget();
    QVERIFY(gitDock != nullptr);
    gitDock->openHistoryTab();
    QApplication::processEvents();

    auto* graphView = gitDock->historyTab()->graphView();
    QVERIFY(graphView != nullptr);
    QPointer<gridlock::ui::GitCommitInspectorWidget> inspector = graphView->inspector();
    auto* inspectorHost = graphView->inspectorPaneHost();
    auto* graphHost = gitDock->historyTab()->graphPaneHost();
    QVERIFY(inspector && inspectorHost && graphHost);

    // 1. Pop out Diff Inspector via its left-aligned button.
    QCOMPARE(inspectorHost->location(), gridlock::ui::PaneDockArea::Bottom);
    QVERIFY(inspector->popOutButton()->isVisibleTo(inspector.data()));
    inspector->popOutButton()->click();
    QApplication::processEvents();
    QCOMPARE(inspectorHost->location(), gridlock::ui::PaneDockArea::Floating);
    QVERIFY(inspectorHost->isFloating());
    QWidget* floatWin = inspectorHost->floatingHostWidget();
    QVERIFY(floatWin != nullptr);
    QCOMPARE(inspector->popOutButton()->toolTip(), QStringLiteral("Redock"));

    // 1b. Floating popup window must be resizable (no fixed-size constraint, expands on resize).
    QVERIFY(floatWin->windowFlags().testFlag(Qt::Window));
    QVERIFY(!floatWin->windowFlags().testFlag(Qt::MSWindowsFixedSizeDialogHint));
    QVERIFY(floatWin->layout() != nullptr);
    QVERIFY(floatWin->layout()->sizeConstraint() != QLayout::SetFixedSize);
    QVERIFY(floatWin->minimumWidth() > 0 && floatWin->minimumHeight() > 0);
    QVERIFY(floatWin->maximumWidth() > floatWin->minimumWidth());
    QVERIFY(floatWin->maximumHeight() > floatWin->minimumHeight());
    floatWin->resize(940, 620);
    QApplication::processEvents();
    QCOMPARE(floatWin->size(), QSize(940, 620));

    // 1c. Exactly ONE visible Pop Out / Redock button inside the popped-out Commit Diff Inspector.
    int visiblePopOutButtons = 0;
    for (QToolButton* btn : floatWin->findChildren<QToolButton*>()) {
      if (btn->property("paneHostRole").toString() == QLatin1String("popout") &&
          btn->isVisibleTo(floatWin)) {
        ++visiblePopOutButtons;
      }
    }
    QCOMPARE(visiblePopOutButtons, 1);
    QVERIFY2(!inspector->popOutButton()->isVisibleTo(floatWin),
             "Inner inspector Pop Out button must be hidden while popped out");
    QVERIFY(inspectorHost->floatingPopOutButton() != nullptr);
    QVERIFY(inspectorHost->floatingPopOutButton()->isVisibleTo(floatWin));

    // 1d. Move button is present, icon-labeled, themed, and exposes Bottom/Left/Right/Redock menu.
    QToolButton* moveBtn = inspectorHost->floatingMoveButton();
    QVERIFY(moveBtn != nullptr);
    QVERIFY(moveBtn->isVisibleTo(floatWin));
    QCOMPARE(moveBtn->toolButtonStyle(), Qt::ToolButtonTextBesideIcon);
    QCOMPARE(moveBtn->popupMode(), QToolButton::InstantPopup);
    QVERIFY(!moveBtn->icon().isNull());
    QVERIFY(moveBtn->menu() != nullptr);
    emit moveBtn->menu()->aboutToShow();
    QStringList moveActions;
    for (QAction* act : moveBtn->menu()->actions()) {
      if (!act->isSeparator()) moveActions.append(act->text());
    }
    QVERIFY(moveActions.contains(QStringLiteral("Bottom")));
    QVERIFY(moveActions.contains(QStringLiteral("Left")));
    QVERIFY(moveActions.contains(QStringLiteral("Right")));
    QVERIFY(moveActions.contains(QStringLiteral("Redock")));

    // 2. Closing the floating window automatically redocks without destroying the widget.
    (void)floatWin->close();
    QApplication::processEvents();
    QVERIFY2(!inspector.isNull(), "Closing floating pane must not destroy its content widget");
    QCOMPARE(inspectorHost->location(), gridlock::ui::PaneDockArea::Bottom);
    QCOMPARE(inspector->popOutButton()->toolTip(), QStringLiteral("Pop Out"));
    QVERIFY2(inspector->popOutButton()->isVisibleTo(inspector.data()),
             "Inner inspector Pop Out button must reappear once redocked");
    QVERIFY(floatWin->isHidden());
    auto* splitter = graphView->findChild<QSplitter*>(QStringLiteral("gitCommitGraphSplitter"));
    QVERIFY(splitter && splitter->indexOf(inspector.data()) >= 0);

    // 3. Move Commit Graph across Left -> Right -> Floating -> Redock (back to Right) -> Bottom.
    QVERIFY(graphHost->moveTo(gridlock::ui::PaneDockArea::Left));
    QApplication::processEvents();
    QCOMPARE(graphHost->location(), gridlock::ui::PaneDockArea::Left);
    QVERIFY(graphHost->externalDockWidget() != nullptr);
    QCOMPARE(mw.dockWidgetArea(graphHost->externalDockWidget()), Qt::LeftDockWidgetArea);

    QVERIFY(graphHost->moveTo(gridlock::ui::PaneDockArea::Right));
    QApplication::processEvents();
    QCOMPARE(graphHost->location(), gridlock::ui::PaneDockArea::Right);
    QCOMPARE(mw.dockWidgetArea(graphHost->externalDockWidget()), Qt::RightDockWidgetArea);

    QVERIFY(graphHost->popOut());
    QApplication::processEvents();
    QCOMPARE(graphHost->location(), gridlock::ui::PaneDockArea::Floating);
    QCOMPARE(graphView->popOutButton()->toolTip(), QStringLiteral("Redock"));

    QVERIFY(graphHost->redock());
    QApplication::processEvents();
    QCOMPARE(graphHost->location(), gridlock::ui::PaneDockArea::Right);
    QCOMPARE(mw.dockWidgetArea(graphHost->externalDockWidget()), Qt::RightDockWidgetArea);

    QVERIFY(graphHost->moveTo(gridlock::ui::PaneDockArea::Bottom));
    QApplication::processEvents();
    QCOMPARE(graphHost->location(), gridlock::ui::PaneDockArea::Bottom);
    QCOMPARE(gitDock->historyTab()->subTabWidget()->indexOf(graphView), 0);

    // 4. Perspective isolation & bottom rail remain intact.
    QCOMPARE(mw.workspacePerspectiveKind(), gridlock::ui::MainWindow::WorkspacePerspective::Source);
    auto* rail = mw.findChild<QWidget*>(QStringLiteral("bottomToolWindowRail"));
    QVERIFY(rail && !rail->isHidden());
  }

  void testLuaLayoutApiEndToEndAndHeadlessSafety() {
    if (QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO).isEmpty()) {
      QSKIP("libgridlock_lua.so not built");
    }

    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    // 1. Headless safety when MainWindow / controller is absent.
    {
      const QByteArray headlessScript =
          "assert(type(gl.layout) == 'table', 'gl.layout table must exist')\n"
          "assert(gl.ui.panes == gl.layout, 'gl.ui.panes must alias gl.layout')\n"
          "local panes = gl.layout.list_panes()\n"
          "assert(type(panes) == 'table' and #panes == 0, 'headless list_panes must be empty')\n"
          "local loc, err1 = gl.layout.get_pane_location('git.graph')\n"
          "assert(loc == nil and type(err1) == 'string', 'headless get_pane_location must return nil, err')\n"
          "local ok1, err2 = gl.layout.move_pane('git.graph', 'left')\n"
          "assert(ok1 == false and type(err2) == 'string', 'headless move_pane must return false, err')\n"
          "local ok2, err3 = gl.layout.pop_out('git.graph')\n"
          "assert(ok2 == false and type(err3) == 'string', 'headless pop_out must return false, err')\n"
          "local ok3, err4 = gl.layout.redock('git.graph')\n"
          "assert(ok3 == false and type(err4) == 'string', 'headless redock must return false, err')\n"
          "gl.ui.set_status_segment('lua_layout_headless', 'PASS')\n";
      const QString initPath = cfgDir.filePath(QStringLiteral("init.lua"));
      QVERIFY(writeTextFile(initPath, headlessScript));

      gridlock::GdbRankCoordinator coord;
      gridlock::core::plugins::PluginManager mgr(&coord);
      QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
      auto* uiReg = mgr.hostBridge()->uiRegistry();
      QVERIFY(uiReg->statusSegment(QStringLiteral("lua_layout_headless")).has_value());
      QCOMPARE(uiReg->statusSegment(QStringLiteral("lua_layout_headless"))->text,
               QStringLiteral("PASS"));
      mgr.unloadAll();
    }

    // 2. Full MainWindow + Lua layout control round-trip & invalid input handling.
    {
      gridlock::ui::MainWindow mw;
      mw.resize(1280, 800);
      mw.show();
      QApplication::processEvents();

      const QByteArray liveScript =
          "local panes = gl.layout.list_panes()\n"
          "local seen = {}\n"
          "for _, id in ipairs(panes) do seen[id] = true end\n"
          "for _, req in ipairs({'git.graph','git.inspector','git.staging','git.notes','git.history','git.worktrees'}) do\n"
          "  assert(seen[req] == true, 'missing pane id: ' .. req)\n"
          "end\n"
          "assert(gl.layout.get_pane_location('git.graph') == 'bottom')\n"
          "assert(gl.layout.move_pane('git.graph', 'left') == true)\n"
          "assert(gl.layout.get_pane_location('git.graph') == 'left')\n"
          "assert(gl.layout.move_pane('git.graph', 'right') == true)\n"
          "assert(gl.layout.get_pane_location('git.graph') == 'right')\n"
          "assert(gl.layout.pop_out('git.graph') == true)\n"
          "assert(gl.layout.get_pane_location('git.graph') == 'floating')\n"
          "assert(gl.layout.redock('git.graph') == true)\n"
          "assert(gl.layout.get_pane_location('git.graph') == 'right')\n"
          "assert(gl.layout.move_pane('git.graph', 'bottom') == true)\n"
          "assert(gl.layout.get_pane_location('git.graph') == 'bottom')\n"
          "assert(gl.layout.pop_out('git.staging') == true)\n"
          "assert(gl.layout.get_pane_location('git.staging') == 'floating')\n"
          "assert(gl.layout.redock('git.staging') == true)\n"
          "assert(gl.layout.get_pane_location('git.staging') == 'bottom')\n"
          "local badLoc, badLocErr = gl.layout.get_pane_location('git.nonexistent')\n"
          "assert(badLoc == nil and type(badLocErr) == 'string')\n"
          "local badAreaOk, badAreaErr = gl.layout.move_pane('git.graph', 'ceiling')\n"
          "assert(badAreaOk == false and type(badAreaErr) == 'string')\n"
          "local badIdOk, badIdErr = gl.layout.pop_out('git.unknown')\n"
          "assert(badIdOk == false and type(badIdErr) == 'string')\n"
          "local emptyArgOk, emptyArgErr = gl.layout.move_pane('', 'left')\n"
          "assert(emptyArgOk == false and type(emptyArgErr) == 'string')\n"
          "gl.ui.set_status_segment('lua_layout_live', 'PASS')\n";
      const QString initPath = cfgDir.filePath(QStringLiteral("init.lua"));
      QVERIFY(writeTextFile(initPath, liveScript));

      gridlock::GdbRankCoordinator coord;
      gridlock::core::plugins::PluginManager mgr(&coord);
      QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
      auto* uiReg = mgr.hostBridge()->uiRegistry();
      QVERIFY(uiReg->statusSegment(QStringLiteral("lua_layout_live")).has_value());
      QCOMPARE(uiReg->statusSegment(QStringLiteral("lua_layout_live"))->text,
               QStringLiteral("PASS"));
      mgr.unloadAll();
    }
  }
};

QTEST_MAIN(TestGitDetachablePanes)
#include "test_git_detachable_panes.moc"
