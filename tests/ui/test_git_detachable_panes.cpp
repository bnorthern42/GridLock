/**
 * @file test_git_detachable_panes.cpp
 * @brief Headless UI and Lua tests for left-aligned Pop Out / Redock controls, movable Git panes
 *        (Bottom, Left, Right, Floating), automatic redock-on-close, and `gl.layout.*` Lua API.
 */

#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/loader/PluginManager.hpp"
#include "ui/docks/git/GitCommitGraphView.hpp"
#include "ui/docks/git/GitCommitInspectorWidget.hpp"
#include "ui/docks/git/GitDockWidget.hpp"
#include "ui/docks/git/GitHistoryBisectTab.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/widgets/DetachablePaneHost.hpp"
#include "ui/widgets/IDetachablePane.hpp"
#include "ui/widgets/PaneLayoutController.hpp"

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
#include <QRegularExpression>
#include <QScopeGuard>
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

int countVisiblePopOutRoleButtons(QWidget* root) {
  if (!root) return 0;
  int count = 0;
  for (QToolButton* btn : root->findChildren<QToolButton*>()) {
    if (btn && btn->property("paneHostRole").toString() == QLatin1String("popout") &&
        btn->isVisibleTo(root)) {
      ++count;
    }
  }
  return count;
}

class SampleDetachablePaneWidget final : public QWidget, public gridlock::ui::IDetachablePane {
 public:
  explicit SampleDetachablePaneWidget(QWidget* parent = nullptr) : QWidget(parent) {
    setObjectName(QStringLiteral("SampleDetachablePaneWidget"));
  }
  [[nodiscard]] QString paneId() const override { return QStringLiteral("sample.custom_pane"); }
  [[nodiscard]] QString paneTitle() const override { return QStringLiteral("Sample Custom Pane"); }
  [[nodiscard]] QSize preferredFloatingSize() const override { return QSize(680, 440); }
  void onDetachedChanged(bool detached) override {
    lastDetached = detached;
    ++detachedEvents;
  }
  void onThemeChanged() override { ++themeEvents; }

  bool lastDetached = false;
  int detachedEvents = 0;
  int themeEvents = 0;
};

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

  void testIDetachablePaneContractNonGitPanesAndLiveThemeSync() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& tm = gridlock::core::ThemeManager::instance();
    const QString origTheme =
        tm.activeThemeId().isEmpty() ? QStringLiteral("gridlock_slate") : tm.activeThemeId();
    auto restoreTheme = qScopeGuard([&tm, origTheme]() { tm.setTheme(origTheme); });
    tm.setTheme(QStringLiteral("gridlock_slate"));

    // 1. Direct DetachablePaneHost wrapping an IDetachablePane widget.
    {
      auto* sample = new SampleDetachablePaneWidget();
      gridlock::ui::DetachablePaneHost host(sample);
      host.resize(640, 400);
      host.show();
      QApplication::processEvents();

      QCOMPARE(host.paneId(), QStringLiteral("sample.custom_pane"));
      QCOMPARE(host.title(), QStringLiteral("Sample Custom Pane"));
      QCOMPARE(countVisiblePopOutRoleButtons(&host), 1);

      QVERIFY(host.popOut(false));
      QApplication::processEvents();
      QVERIFY(host.isFloating());
      QCOMPARE(sample->detachedEvents, 1);
      QVERIFY(sample->lastDetached);

      QWidget* floatWin = host.floatingHostWidget();
      QVERIFY(floatWin != nullptr);
      QVERIFY(floatWin->windowFlags().testFlag(Qt::Window));
      QVERIFY(!floatWin->windowFlags().testFlag(Qt::MSWindowsFixedSizeDialogHint));
      QVERIFY(floatWin->layout() && floatWin->layout()->sizeConstraint() != QLayout::SetFixedSize);
      QCOMPARE(countVisiblePopOutRoleButtons(floatWin), 1);
      floatWin->resize(820, 540);
      QApplication::processEvents();
      QCOMPARE(floatWin->size(), QSize(820, 540));

      const int preThemeCount = sample->themeEvents;
      tm.setTheme(QStringLiteral("one_light"));
      QApplication::processEvents();
      QVERIFY(sample->themeEvents > preThemeCount);

      static const QRegularExpression kPlaceholderRe(QStringLiteral("%[0-9]"));
      for (QWidget* styled : {static_cast<QWidget*>(&host), floatWin,
                              floatWin->findChild<QWidget*>(QStringLiteral("gitPaneFloatingHeader"))}) {
        if (!styled) continue;
        QVERIFY2(!styled->styleSheet().contains(kPlaceholderRe),
                 qPrintable(QStringLiteral("Unreplaced QSS placeholder in %1: %2")
                                .arg(styled->objectName(), styled->styleSheet())));
      }

      (void)floatWin->close();
      QApplication::processEvents();
      QVERIFY(!host.isFloating());
      QCOMPARE(sample->detachedEvents, 2);
      QVERIFY(!sample->lastDetached);
      QVERIFY(host.isAncestorOf(sample));
      tm.setTheme(QStringLiteral("gridlock_slate"));
      QApplication::processEvents();
    }

    // 2. Non-Git migrated panes in MainWindow: Memory View, Build/Terminal tabs, and VariablesDock.
    gridlock::ui::MainWindow mw;
    mw.resize(1280, 820);
    mw.show();
    QApplication::processEvents();

    auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    auto* bottomPopBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomTabsPopOutBtn"));
    auto* bottomMoveBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomTabsMoveBtn"));
    QVERIFY(bottomTabs && bottomPopBtn && bottomMoveBtn);

    // 2a. Active Build tab: single visible Pop Out button on left corner of BottomConsoleTabs.
    QVERIFY(bottomPopBtn->isVisibleTo(bottomTabs));
    QCOMPARE(bottomPopBtn->toolTip(), QStringLiteral("Pop Out"));
    bottomPopBtn->click();
    QApplication::processEvents();
    QCOMPARE(bottomPopBtn->toolTip(), QStringLiteral("Redock"));
    bottomPopBtn->click();
    QApplication::processEvents();
    QCOMPARE(bottomPopBtn->toolTip(), QStringLiteral("Pop Out"));

    // 2b. Memory View: bespoke pop-out removed, implements IDetachablePane, zero duplicate buttons.
    mw.openMemoryView();
    QApplication::processEvents();
    QPointer<gridlock::ui::MemView> mv = mw.findChild<gridlock::ui::MemView*>();
    QVERIFY(mv != nullptr);
    QCOMPARE(mv->paneId(), QStringLiteral("memory.view"));
    QVERIFY(mv->detachablePaneHost() != nullptr);
    auto* memPopBtn = mv->findChild<QToolButton*>(QStringLiteral("memPopOutBtn"));
    QVERIFY(memPopBtn != nullptr);
    QVERIFY2(memPopBtn->isVisibleTo(mv.data()),
             "Docked MemView must display its left-side #memPopOutBtn");
    QVERIFY2(!bottomPopBtn->isVisibleTo(bottomTabs),
             "BottomConsoleTabs corner Pop Out button must hide while docked MemView shows #memPopOutBtn");

    memPopBtn->click();
    QApplication::processEvents();
    QVERIFY(mv->isPoppedOut());
    QWidget* memFloatWin = mv->detachablePaneHost()->floatingHostWidget();
    QVERIFY(memFloatWin != nullptr);
    QCOMPARE(countVisiblePopOutRoleButtons(memFloatWin), 1);
    QVERIFY2(!memPopBtn->isVisibleTo(memFloatWin),
             "Inner #memPopOutBtn must hide while MemView is popped out");
    memFloatWin->resize(1020, 660);
    QApplication::processEvents();
    QCOMPARE(memFloatWin->size(), QSize(1020, 660));

    // Live theme switch while MemView is floating: zero unreplaced QString::arg placeholders.
    static const QRegularExpression kPlaceholderRe(QStringLiteral("%[0-9]"));
    tm.setTheme(QStringLiteral("one_light"));
    QApplication::processEvents();
    if (auto* hdr = memFloatWin->findChild<QWidget*>(QStringLiteral("gitPaneFloatingHeader"))) {
      QVERIFY(!hdr->styleSheet().contains(kPlaceholderRe));
    }
    if (auto* corner = mw.findChild<QWidget*>(QStringLiteral("bottomTabsLeftCorner"))) {
      QVERIFY(!corner->styleSheet().contains(kPlaceholderRe));
    }
    tm.setTheme(QStringLiteral("gridlock_slate"));
    QApplication::processEvents();

    // Closing floating MemView window auto-redocks without destroying MemView.
    (void)memFloatWin->close();
    QApplication::processEvents();
    QVERIFY(!mv.isNull());
    QVERIFY(!mv->isPoppedOut());
    QVERIFY(memPopBtn->isVisibleTo(mv.data()));

    // 2c. Sidebar QDockWidget (VariablesDock): left-side #dockFloatBtn + #dockMoveBtn + resizable float.
    mw.setWorkspacePerspective(gridlock::ui::MainWindow::WorkspacePerspective::Debug);
    QApplication::processEvents();
    auto* varsDock = mw.findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
    QVERIFY(varsDock && varsDock->titleBarWidget());
    auto* dockHdrLay = qobject_cast<QHBoxLayout*>(varsDock->titleBarWidget()->layout());
    auto* dockFloatBtn = varsDock->titleBarWidget()->findChild<QToolButton*>(QStringLiteral("dockFloatBtn"));
    auto* dockMoveBtn = varsDock->titleBarWidget()->findChild<QToolButton*>(QStringLiteral("dockMoveBtn"));
    QVERIFY(dockHdrLay && dockFloatBtn && dockMoveBtn);
    QCOMPARE(dockHdrLay->indexOf(dockFloatBtn), 0);
    QVERIFY(!varsDock->titleBarWidget()->styleSheet().contains(kPlaceholderRe));

    mw.toggleDockFloating(varsDock);
    QApplication::processEvents();
    QVERIFY(mw.isDockFloating(varsDock));
    QVERIFY(varsDock->maximumWidth() > varsDock->minimumWidth());
    QVERIFY(varsDock->maximumHeight() > varsDock->minimumHeight());
    varsDock->resize(680, 480);
    QApplication::processEvents();
    QCOMPARE(varsDock->size(), QSize(680, 480));
    QCOMPARE(dockFloatBtn->toolTip(), QStringLiteral("Redock"));
    mw.redockWidget(varsDock);
    QApplication::processEvents();
    QVERIFY(!mw.isDockFloating(varsDock));
    QCOMPARE(dockFloatBtn->toolTip(), QStringLiteral("Pop Out"));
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
          "for _, req in ipairs({\n"
          "  'git.dock','git.graph','git.inspector','git.staging','git.notes','git.history','git.worktrees','git.branches',\n"
          "  'memory.view','terminal.sessions','build.diagnostics','diagnostics.code','search.find_in_files',\n"
          "  'debug.program_output','debug.gdb_console','debug.evaluator','mpi.diagnostics','mpi.caliper',\n"
          "  'threads.openmp','threads.os','tools.packages','docs.reference',\n"
          "  'explorer.project','debug.variables','memory.registers','debug.watch','binary.symbols',\n"
          "  'debug.call_stack','debug.breakpoints','mpi.server_rack'\n"
          "}) do\n"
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
          "assert(gl.layout.pop_out('memory.view') == true)\n"
          "assert(gl.layout.get_pane_location('memory.view') == 'floating')\n"
          "assert(gl.layout.redock('memory.view') == true)\n"
          "assert(gl.layout.get_pane_location('memory.view') == 'bottom')\n"
          "assert(gl.layout.move_pane('terminal.sessions', 'right') == true)\n"
          "assert(gl.layout.get_pane_location('terminal.sessions') == 'right')\n"
          "assert(gl.layout.move_pane('terminal.sessions', 'bottom') == true)\n"
          "assert(gl.layout.get_pane_location('terminal.sessions') == 'bottom')\n"
          "assert(gl.layout.pop_out('debug.variables') == true)\n"
          "assert(gl.layout.get_pane_location('debug.variables') == 'floating')\n"
          "assert(gl.layout.redock('debug.variables') == true)\n"
          "assert(gl.layout.get_pane_location('debug.variables') == 'right')\n"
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
