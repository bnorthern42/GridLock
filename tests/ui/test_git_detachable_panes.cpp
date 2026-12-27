/**
 * @file test_git_detachable_panes.cpp
 * @brief Streamlined headless UI and Lua tests for DetachablePaneHost, IDetachablePane,
 *        PaneLayoutController, single-button anti-duplication, and `gl.layout.*` across all panes.
 */

#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/ThemeManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/plugins/loader/PluginManager.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/preferences/PreferencesDialog.hpp"
#include "ui/dialogs/preferences/PreferencesGitPage.hpp"
#include "ui/dialogs/preferences/PreferencesRefactorPage.hpp"
#include "ui/docks/FindInFilesDockWidget.hpp"
#include "ui/docks/git/GitCommitGraphView.hpp"
#include "ui/docks/git/GitCommitInspectorWidget.hpp"
#include "ui/docks/git/GitDockWidget.hpp"
#include "ui/docks/git/GitHistoryBisectTab.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/views/memory/MemView.hpp"
#include "ui/widgets/DetachablePaneHost.hpp"
#include "ui/widgets/IDetachablePane.hpp"
#include "ui/widgets/PaneLayoutController.hpp"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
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

int countVisiblePopOutButtons(QWidget* root) {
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

int countPhysicalMoveButtons(QWidget* root) {
  if (!root) return 0;
  int count = 0;
  for (QToolButton* btn : root->findChildren<QToolButton*>()) {
    if (!btn) continue;
    const QString role = btn->property("paneHostRole").toString();
    const QString obj = btn->objectName();
    if (role == QLatin1String("move") || obj.contains(QStringLiteral("MoveBtn")) ||
        btn->text().compare(QStringLiteral("Move"), Qt::CaseInsensitive) == 0) {
      ++count;
    }
  }
  return count;
}

QAction* findMenuActionByText(QMenu* menu, const QString& text) {
  if (!menu) return nullptr;
  for (QAction* act : menu->actions()) {
    if (!act) continue;
    if (act->text() == text) return act;
    if (QMenu* sub = act->menu()) {
      if (QAction* nested = findMenuActionByText(sub, text)) return nested;
    }
  }
  return nullptr;
}

class SampleDetachablePane final : public QWidget, public gridlock::ui::IDetachablePane {
 public:
  explicit SampleDetachablePane(QWidget* parent = nullptr) : QWidget(parent) {
    setObjectName(QStringLiteral("SampleDetachablePane"));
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
  void testSharedDetachablePaneHostContractOnce() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    auto& tm = gridlock::core::ThemeManager::instance();
    const QString origTheme =
        tm.activeThemeId().isEmpty() ? QStringLiteral("gridlock_slate") : tm.activeThemeId();
    auto restoreTheme = qScopeGuard([&tm, origTheme]() { tm.setTheme(origTheme); });
    tm.setTheme(QStringLiteral("gridlock_slate"));

    QMainWindow hostMainWin;
    hostMainWin.resize(900, 600);
    QPointer<SampleDetachablePane> sample = new SampleDetachablePane();
    gridlock::ui::DetachablePaneHost host(sample.data());
    host.setMainWindow(&hostMainWin);
    hostMainWin.setCentralWidget(&host);
    hostMainWin.show();
    QApplication::processEvents();

    // 1. Identity, left-side Pop Out button, zero physical Move buttons while docked.
    QCOMPARE(host.paneId(), QStringLiteral("sample.custom_pane"));
    QCOMPARE(host.title(), QStringLiteral("Sample Custom Pane"));
    QCOMPARE(countVisiblePopOutButtons(&host), 1);
    QCOMPARE(countPhysicalMoveButtons(&host), 0);
    QVERIFY(host.embeddedPopOutButton() != nullptr);
    QCOMPARE(host.embeddedPopOutButton()->toolTip(), QStringLiteral("Pop Out"));
    QVERIFY(!host.embeddedPopOutButton()->accessibleName().isEmpty());

    // 2. Right-click / keyboard context menu on docked header exposes Move To (Bottom/Left/Right),
    //    Pop Out / Float, and Redock, checks/disables current area, and moves cleanly.
    auto* embeddedHeader =
        host.findChild<QWidget*>(QStringLiteral("detachablePaneEmbeddedHeader_sample_custom_pane"));
    QVERIFY(embeddedHeader != nullptr);
    QCOMPARE(embeddedHeader->contextMenuPolicy(), Qt::CustomContextMenu);
    QContextMenuEvent kbdCtx(QContextMenuEvent::Keyboard, embeddedHeader->rect().center(),
                             embeddedHeader->mapToGlobal(embeddedHeader->rect().center()));
    QApplication::sendEvent(embeddedHeader, &kbdCtx);
    QApplication::processEvents();
    QPointer<QMenu> ctxMenu = host.activeContextMenu();
    QVERIFY(ctxMenu != nullptr);
    QVERIFY(findMenuActionByText(ctxMenu, QStringLiteral("Move To")) != nullptr);
    QAction* bottomAct = findMenuActionByText(ctxMenu, QStringLiteral("Bottom"));
    QAction* leftAct = findMenuActionByText(ctxMenu, QStringLiteral("Left"));
    QAction* rightAct = findMenuActionByText(ctxMenu, QStringLiteral("Right"));
    QAction* popOutAct = findMenuActionByText(ctxMenu, QStringLiteral("Pop Out / Float"));
    QAction* redockAct = findMenuActionByText(ctxMenu, QStringLiteral("Redock"));
    QVERIFY(bottomAct && leftAct && rightAct && popOutAct && redockAct);
    QVERIFY(bottomAct->isChecked() && !bottomAct->isEnabled());
    QVERIFY(!leftAct->isChecked() && leftAct->isEnabled());
    QVERIFY(!rightAct->isChecked() && rightAct->isEnabled());
    QVERIFY(!popOutAct->isChecked() && popOutAct->isEnabled());
    QVERIFY(!redockAct->isEnabled());

    // Trigger Move To -> Left from context menu and verify zero physical Move buttons on dock title bar.
    leftAct->trigger();
    QApplication::processEvents();
    QCOMPARE(host.location(), gridlock::ui::PaneDockArea::Left);
    QVERIFY(host.externalDockWidget() != nullptr);
    QCOMPARE(countPhysicalMoveButtons(host.externalDockWidget()), 0);
    QCOMPARE(countVisiblePopOutButtons(host.externalDockWidget()), 1);

    // Reopen context menu on Left dock title bar and trigger Pop Out / Float.
    QWidget* dockTitleBar = host.externalDockWidget()->titleBarWidget();
    QVERIFY(dockTitleBar != nullptr);
    emit dockTitleBar->customContextMenuRequested(dockTitleBar->rect().center());
    QApplication::processEvents();
    ctxMenu = host.activeContextMenu();
    QVERIFY(ctxMenu != nullptr);
    QAction* leftCheckAct = findMenuActionByText(ctxMenu, QStringLiteral("Left"));
    QAction* floatTriggerAct = findMenuActionByText(ctxMenu, QStringLiteral("Pop Out / Float"));
    QVERIFY(leftCheckAct && leftCheckAct->isChecked() && !leftCheckAct->isEnabled());
    QVERIFY(floatTriggerAct && floatTriggerAct->isEnabled());
    floatTriggerAct->trigger();
    QApplication::processEvents();
    QVERIFY(host.isFloating());
    QCOMPARE(sample->detachedEvents, 1);
    QVERIFY(sample->lastDetached);

    // 3. Floating window: resizable Qt::Window, single visible Redock button, zero physical Move buttons.
    QWidget* floatWin = host.floatingHostWidget();
    QVERIFY(floatWin != nullptr);
    QVERIFY(floatWin->windowFlags().testFlag(Qt::Window));
    QVERIFY(!floatWin->windowFlags().testFlag(Qt::MSWindowsFixedSizeDialogHint));
    QVERIFY(floatWin->layout() && floatWin->layout()->sizeConstraint() != QLayout::SetFixedSize);
    QVERIFY(floatWin->minimumWidth() > 0 && floatWin->minimumHeight() > 0);
    QVERIFY(floatWin->maximumWidth() > floatWin->minimumWidth());
    QVERIFY(floatWin->maximumHeight() > floatWin->minimumHeight());
    floatWin->resize(860, 560);
    QApplication::processEvents();
    QCOMPARE(floatWin->size(), QSize(860, 560));
    QCOMPARE(countVisiblePopOutButtons(floatWin), 1);
    QCOMPARE(countPhysicalMoveButtons(floatWin), 0);
    QCOMPARE(host.floatingPopOutButton()->toolTip(), QStringLiteral("Redock"));
    QVERIFY(!host.floatingPopOutButton()->accessibleName().isEmpty());

    // Open context menu on floating header, verify live Dark <-> Light QSS with zero placeholders.
    auto* floatHdr = floatWin->findChild<QWidget*>(QStringLiteral("gitPaneFloatingHeader"));
    QVERIFY(floatHdr != nullptr);
    emit floatHdr->customContextMenuRequested(floatHdr->rect().center());
    QApplication::processEvents();
    ctxMenu = host.activeContextMenu();
    QVERIFY(ctxMenu != nullptr);
    QAction* floatingPopOutAct = findMenuActionByText(ctxMenu, QStringLiteral("Pop Out / Float"));
    QAction* floatingRedockAct = findMenuActionByText(ctxMenu, QStringLiteral("Redock"));
    QVERIFY(floatingPopOutAct && floatingPopOutAct->isChecked() && !floatingPopOutAct->isEnabled());
    QVERIFY(floatingRedockAct && floatingRedockAct->isEnabled());

    static const QRegularExpression kPlaceholderRe(QStringLiteral("%[0-9]"));
    QVERIFY(!ctxMenu->styleSheet().contains(kPlaceholderRe));
    const int preThemeEvents = sample->themeEvents;
    tm.setTheme(QStringLiteral("one_light"));
    QApplication::processEvents();
    QVERIFY(sample->themeEvents > preThemeEvents);
    for (QWidget* w : {static_cast<QWidget*>(&host), floatWin, floatHdr,
                       static_cast<QWidget*>(ctxMenu.data())}) {
      if (w) QVERIFY(!w->styleSheet().contains(kPlaceholderRe));
    }

    // Trigger Redock via context menu -> returns to last docked area (Left), then move back Bottom.
    floatingRedockAct->trigger();
    QApplication::processEvents();
    QVERIFY(!host.isFloating());
    QCOMPARE(host.location(), gridlock::ui::PaneDockArea::Left);
    QCOMPARE(sample->detachedEvents, 2);
    QVERIFY(!sample->lastDetached);
    QVERIFY(host.moveToArea(gridlock::ui::PaneDockArea::Bottom, false));

    // 4. Closing floating window auto-redocks without destroying the hosted widget.
    QVERIFY(host.popOut(false));
    QApplication::processEvents();
    floatWin = host.floatingHostWidget();
    QVERIFY(floatWin != nullptr);
    (void)floatWin->close();
    QApplication::processEvents();
    QVERIFY(!sample.isNull());
    QVERIFY(!host.isFloating());
    QCOMPARE(sample->detachedEvents, 4);
    QVERIFY(!sample->lastDetached);
    QVERIFY(host.isAncestorOf(sample.data()));
    hostMainWin.takeCentralWidget();
  }

  void testMainWindowSingleButtonAntiDuplicationAndLuaLoop() {
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    // 1. Headless Lua safety when no MainWindow / layout controller exists.
    if (!QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO).isEmpty()) {
      const QByteArray headlessScript =
          "assert(type(gl.layout) == 'table' and gl.ui.panes == gl.layout)\n"
          "assert(#gl.layout.list_panes() == 0)\n"
          "local loc, e1 = gl.layout.get_pane_location('git.graph')\n"
          "assert(loc == nil and type(e1) == 'string')\n"
          "local ok, e2 = gl.layout.move_pane('git.graph', 'left')\n"
          "assert(ok == false and type(e2) == 'string')\n"
          "gl.ui.set_status_segment('lua_layout_headless', 'PASS')\n";
      QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), headlessScript));
      gridlock::GdbRankCoordinator coord;
      gridlock::core::plugins::PluginManager mgr(&coord);
      QVERIFY(mgr.loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
      const auto segHeadless =
          mgr.hostBridge()->uiRegistry()->statusSegment(QStringLiteral("lua_layout_headless"));
      QVERIFY(segHeadless.has_value());
      QCOMPARE(segHeadless->text, QStringLiteral("PASS"));
      mgr.unloadAll();
    }

    // 2. Single MainWindow verification across BottomConsoleTabs, MemView, Git, and sidebar docks.
    gridlock::ui::MainWindow mw;
    mw.resize(1280, 820);
    mw.show();
    QApplication::processEvents();

    auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
    auto* bottomPopBtn = mw.findChild<QToolButton*>(QStringLiteral("bottomTabsPopOutBtn"));
    QVERIFY(bottomTabs && bottomPopBtn);
    QVERIFY(bottomPopBtn->isVisibleTo(bottomTabs));
    QCOMPARE(countPhysicalMoveButtons(&mw), 0);

    // Docked MemView hides #bottomTabsPopOutBtn so only #memPopOutBtn is visible; popping out hides #memPopOutBtn.
    mw.openMemoryView();
    QApplication::processEvents();
    auto* mv = mw.findChild<gridlock::ui::MemView*>();
    auto* memPopBtn = mv ? mv->findChild<QToolButton*>(QStringLiteral("memPopOutBtn")) : nullptr;
    QVERIFY(mv && memPopBtn);
    QVERIFY(memPopBtn->isVisibleTo(mv) && !bottomPopBtn->isVisibleTo(bottomTabs));
    memPopBtn->click();
    QApplication::processEvents();
    QVERIFY(mv->isPoppedOut());
    QCOMPARE(countVisiblePopOutButtons(mv->detachablePaneHost()->floatingHostWidget()), 1);
    (void)mv->detachablePaneHost()->floatingHostWidget()->close();
    QApplication::processEvents();
    QVERIFY(!mv->isPoppedOut());

    // Docked GitCommitInspectorWidget & sidebar QDockWidget left-side button placement.
    auto* gitDock = mw.gitDockWidget();
    QVERIFY(gitDock != nullptr);
    QCOMPARE(countPhysicalMoveButtons(gitDock), 0);
    gitDock->openGraphTab();
    QApplication::processEvents();
    auto* graphView = gitDock->graphView();
    auto* inspector = graphView ? graphView->inspector() : nullptr;
    QVERIFY(graphView && inspector);
    QCOMPARE(qobject_cast<QHBoxLayout*>(graphView->headerBar()->layout())->indexOf(graphView->popOutButton()), 0);
    QCOMPARE(qobject_cast<QHBoxLayout*>(inspector->summaryBar()->layout())->indexOf(inspector->popOutButton()), 0);

    auto* varsDock = mw.findChild<QDockWidget*>(QStringLiteral("VariablesDock"));
    QVERIFY(varsDock && varsDock->titleBarWidget());
    auto* dockFloatBtn = varsDock->titleBarWidget()->findChild<QToolButton*>(QStringLiteral("dockFloatBtn"));
    QVERIFY(dockFloatBtn != nullptr);
    QCOMPARE(qobject_cast<QHBoxLayout*>(varsDock->titleBarWidget()->layout())->indexOf(dockFloatBtn), 0);

    // 3. Compact loop over all registered pane IDs via Lua gl.layout.* (plus invalid-input checks).
    if (!QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO).isEmpty()) {
      const QByteArray liveScript =
          "gl.ui.create_panel({key = 'dyn_right', title = 'Dyn Right', kind = 'text', dock = 'right'})\n"
          "gl.ui.create_panel({key = 'dyn_bottom', title = 'Dyn Bottom', kind = 'text', dock = 'bottom'})\n"
          "local panes = gl.layout.list_panes()\n"
          "local seen = {}\n"
          "for _, id in ipairs(panes) do\n"
          "  seen[id] = true\n"
          "  local loc = gl.layout.get_pane_location(id)\n"
          "  assert(loc == 'bottom' or loc == 'left' or loc == 'right' or loc == 'floating',\n"
          "         'unexpected location for ' .. id .. ': ' .. tostring(loc))\n"
          "end\n"
          "local required = {\n"
          "  'git.dock','git.staging','git.stashes','git.graph','git.inspector','git.reflog',\n"
          "  'git.bisect','git.branches','git.worktrees','git.notes','memory.view','terminal.sessions',\n"
          "  'build.diagnostics','diagnostics.code','search.find_in_files','debug.program_output',\n"
          "  'debug.gdb_console','debug.evaluator','mpi.diagnostics','mpi.caliper',\n"
          "  'threads.openmp','threads.os','tools.packages','docs.reference',\n"
          "  'explorer.project','debug.variables','memory.registers','debug.watch',\n"
          "  'binary.symbols','plugins.report','plugins.panels','plugins.panel.dyn_bottom',\n"
          "  'debug.call_stack','debug.breakpoints','mpi.server_rack','debug.execution_control'\n"
          "}\n"
          "for _, req in ipairs(required) do\n"
          "  assert(seen[req] == true, 'missing registered pane id: ' .. req)\n"
          "end\n"
          "for _, sample in ipairs({'git.graph','git.inspector','memory.view','terminal.sessions','debug.variables'}) do\n"
          "  local home = gl.layout.get_pane_location(sample)\n"
          "  assert(gl.layout.move_pane(sample, 'left') == true and gl.layout.get_pane_location(sample) == 'left')\n"
          "  assert(gl.layout.pop_out(sample) == true and gl.layout.get_pane_location(sample) == 'floating')\n"
          "  assert(gl.layout.redock(sample) == true and gl.layout.get_pane_location(sample) == 'left')\n"
          "  assert(gl.layout.move_pane(sample, home) == true and gl.layout.get_pane_location(sample) == home)\n"
          "end\n"
          "local badLoc, badErr = gl.layout.get_pane_location('nonexistent.pane')\n"
          "assert(badLoc == nil and type(badErr) == 'string')\n"
          "local badMove, moveErr = gl.layout.move_pane('git.graph', 'ceiling')\n"
          "assert(badMove == false and type(moveErr) == 'string')\n"
          "gl.ui.set_status_segment('lua_layout_live', 'PASS')\n";
      QVERIFY(writeTextFile(cfgDir.filePath(QStringLiteral("init.lua")), liveScript));
      auto* mwMgr = mw.pluginManager();
      QVERIFY(mwMgr && mwMgr->hostBridge() && mwMgr->hostBridge()->uiRegistry());
      mwMgr->unloadAll();
      QVERIFY(mwMgr->loadPluginFromPath(QStringLiteral(GRIDLOCK_LUA_PLUGIN_SO)));
      const auto segLive =
          mwMgr->hostBridge()->uiRegistry()->statusSegment(QStringLiteral("lua_layout_live"));
      QVERIFY(segLive.has_value());
      QCOMPARE(segLive->text, QStringLiteral("PASS"));
      mwMgr->unloadAll();
    }

    auto* rail = mw.findChild<QWidget*>(QStringLiteral("bottomToolWindowRail"));
    QVERIFY(rail && !rail->isHidden());

    // 4. Floating teardown must delete owned EmbeddedWrapper content (no leak), and
    //    PaneLayoutController must avoid duplicate signals on re-register and prune destroyed hosts.
    {
      gridlock::ui::PaneLayoutController ctrl(nullptr);
      QPointer<QWidget> ownedContent = new QWidget();
      auto* tempHost = new gridlock::ui::DetachablePaneHost(
          QStringLiteral("test.temp_pane"), QStringLiteral("Temp Pane"), ownedContent.data());
      ctrl.registerPane(tempHost);
      ctrl.unregisterPane(QStringLiteral("test.temp_pane"));
      ctrl.registerPane(tempHost);

      int locChangedCount = 0;
      QObject::connect(&ctrl, &gridlock::ui::PaneLayoutController::paneLocationChanged,
                       [&locChangedCount](const QString&, const QString&) { ++locChangedCount; });
      tempHost->popOut(false);
      QCOMPARE(locChangedCount, 1);

      delete tempHost;
      QVERIFY(ownedContent.isNull());
      QVERIFY(!ctrl.hasRegisteredPane(QStringLiteral("test.temp_pane")));
    }
  }

  void testTopLevelRefactorAndWindowMenus() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    const QString cppPath = wsDir.filePath(QStringLiteral("sample.cpp"));
    const QString txtPath = wsDir.filePath(QStringLiteral("notes.txt"));
    QVERIFY(writeTextFile(cppPath, "struct Point {\n  int x;\n  int y;\n};\n"));
    QVERIFY(writeTextFile(txtPath, "plain text notes\n"));

    gridlock::ui::MainWindow mw;
    mw.resize(1280, 820);
    mw.show();
    QApplication::processEvents();

    // 1. Top-level menu bar contains &Refactor and &Window with zero duplicate mnemonics.
    QMenuBar* mb = mw.menuBar();
    QVERIFY(mb != nullptr);
    QSet<QChar> mnemonics;
    QMenu* refactorMenu = nullptr;
    QMenu* windowMenu = nullptr;
    for (QAction* topAct : mb->actions()) {
      QMenu* m = topAct ? topAct->menu() : nullptr;
      if (!m) continue;
      if (m->objectName() == QLatin1String("menuRefactor")) refactorMenu = m;
      if (m->objectName() == QLatin1String("menuWindow")) windowMenu = m;
      const QString title = m->title();
      const int amp = title.indexOf(QLatin1Char('&'));
      QVERIFY2(amp >= 0 && amp + 1 < title.size(), qPrintable(title));
      const QChar key = title.at(amp + 1).toLower();
      QVERIFY2(!mnemonics.contains(key),
               qPrintable(QStringLiteral("Duplicate top-level mnemonic '%1' on menu '%2'")
                              .arg(key, title)));
      mnemonics.insert(key);
    }
    QVERIFY(refactorMenu != nullptr);
    QVERIFY(windowMenu != nullptr);
    QCOMPARE(refactorMenu->title(), QStringLiteral("&Refactor"));
    QCOMPARE(windowMenu->title(), QStringLiteral("&Window"));

    // 2. Refactor menu dynamically reflects C++ vs read-only vs unsupported language.
    auto* tabMgr = mw.editorTabManager();
    QVERIFY(tabMgr != nullptr);
    tabMgr->openFile(cppPath);
    QApplication::processEvents();
    auto* sv = mw.sourceCodeView();
    QVERIFY(sv != nullptr);
    sv->goToLine(2);
    QApplication::processEvents();

    emit refactorMenu->aboutToShow();
    auto findByObj = [](QMenu* menu, const QString& obj) -> QAction* {
      for (QAction* a : menu->actions()) {
        if (!a || a->isSeparator()) continue;
        if (a->objectName() == obj) return a;
        if (QMenu* sub = a->menu()) {
          for (QAction* sa : sub->actions()) {
            if (sa && sa->objectName() == obj) return sa;
          }
        }
      }
      return nullptr;
    };
    QAction* ctorAct = findByObj(refactorMenu, QStringLiteral("refactorAction_generate_constructor"));
    QAction* codeAct = findByObj(refactorMenu, QStringLiteral("refactorAction_lsp_code_actions"));
    QVERIFY(ctorAct && codeAct);
    QVERIFY(ctorAct->isEnabled());
    if (!codeAct->isEnabled()) QVERIFY(!codeAct->toolTip().isEmpty());

    sv->setReadOnly(true);
    emit refactorMenu->aboutToShow();
    ctorAct = findByObj(refactorMenu, QStringLiteral("refactorAction_generate_constructor"));
    QVERIFY(ctorAct && !ctorAct->isEnabled() && !ctorAct->toolTip().isEmpty());
    sv->setReadOnly(false);

    tabMgr->openFile(txtPath);
    QApplication::processEvents();
    emit refactorMenu->aboutToShow();
    QVERIFY(findByObj(refactorMenu, QStringLiteral("refactorAction_generate_constructor")) == nullptr);
    QAction* fallbackAct = findByObj(refactorMenu, QStringLiteral("refactorAction_toggle_line_comment"));
    QVERIFY(fallbackAct && !fallbackAct->isEnabled() && !fallbackAct->toolTip().isEmpty());

    // 3. Window menu tracks last-focused/active detachable pane even when focus shifts to menu bar
    //    or central editor, and triggers Move / Pop Out / Redock All cleanly.
    mw.setWorkspacePerspective(QStringLiteral("Debug"));
    mw.openMemoryView();
    QApplication::processEvents();
    auto* mv = mw.findChild<gridlock::ui::MemView*>();
    QVERIFY(mv != nullptr);
    mv->setFocus();
    QApplication::processEvents();

    // Shift focus away from MemView onto the menu bar (simulating clicking "Window").
    if (QMenuBar* mb = mw.menuBar()) mb->setFocus();
    QApplication::processEvents();

    emit windowMenu->aboutToShow();
    QAction* popOutAct = findByObj(windowMenu, QStringLiteral("actionWindowPopOutCurrentPane"));
    QAction* redockAllAct = findByObj(windowMenu, QStringLiteral("actionWindowRedockAllFloating"));
    QMenu* moveSub = windowMenu->findChild<QMenu*>(QStringLiteral("menuWindowMoveCurrentPane"));
    QVERIFY(popOutAct && redockAllAct && moveSub);
    QVERIFY(popOutAct->isEnabled());
    QAction* moveLeftAct = findByObj(moveSub, QStringLiteral("actionWindowMovePaneLeft"));
    QVERIFY(moveLeftAct && moveLeftAct->isEnabled());
    QVERIFY(!redockAllAct->isEnabled() && !redockAllAct->toolTip().isEmpty());

    popOutAct->trigger();
    QApplication::processEvents();
    QVERIFY(mv->isPoppedOut());

    emit windowMenu->aboutToShow();
    redockAllAct = findByObj(windowMenu, QStringLiteral("actionWindowRedockAllFloating"));
    QVERIFY(redockAllAct && redockAllAct->isEnabled());
    redockAllAct->trigger();
    QApplication::processEvents();
    QVERIFY(!mv->isPoppedOut());

    // 4. Window -> Zen Mode toggles on/off cleanly and restores prior dock visibility.
    auto* projDock = mw.findChild<QDockWidget*>(QStringLiteral("ProjectExplorerDock"));
    QVERIFY(projDock != nullptr);
    const bool projVisibleBeforeZen = projDock->isVisible();
    emit windowMenu->aboutToShow();
    QAction* zenAct = findByObj(windowMenu, QStringLiteral("actionWindowZenMode"));
    QVERIFY(zenAct && zenAct->isCheckable() && !zenAct->isChecked());
    zenAct->trigger();
    QApplication::processEvents();
    QVERIFY(!projDock->isVisible());

    emit windowMenu->aboutToShow();
    zenAct = findByObj(windowMenu, QStringLiteral("actionWindowZenMode"));
    QVERIFY(zenAct && zenAct->isChecked());
    zenAct->trigger();
    QApplication::processEvents();
    QCOMPARE(projDock->isVisible(), projVisibleBeforeZen);

    // 5. Help -> Documentation (hpcdebug.com) has tooltips enabled and carries expected URL.
    auto* helpMenu = mw.findChild<QMenu*>(QStringLiteral("menuHelp"));
    QVERIFY(helpMenu != nullptr);
    QVERIFY(helpMenu->toolTipsVisible());
    QAction* docsAct = findByObj(helpMenu, QStringLiteral("actionHelpOnlineDocs"));
    QVERIFY(docsAct != nullptr);
    QVERIFY(docsAct->text().contains(QStringLiteral("hpcdebug.com")));
    QVERIFY(docsAct->toolTip().contains(QStringLiteral("https://hpcdebug.com")));
    QCOMPARE(docsAct->property("helpDocsUrl").toString(), QStringLiteral("https://hpcdebug.com"));
  }

  void testPreferencesGitAndRefactorPagesAndInfoExclude() {
    QTemporaryDir cfgDir;
    QTemporaryDir repoDir;
    QTemporaryDir nonRepoDir;
    QVERIFY(cfgDir.isValid() && repoDir.isValid() && nonRepoDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    // 1. Temp repo with .git/ (no info/ yet) and tracked .gitignore.
    QVERIFY(QDir(repoDir.path()).mkpath(QStringLiteral(".git")));
    const QString gitignorePath = repoDir.filePath(QStringLiteral(".gitignore"));
    const QByteArray origGitignore = "*.orig\nbuild/\n";
    QVERIFY(writeTextFile(gitignorePath, origGitignore));

    // Seed .git/info/exclude with comments and an unrelated pattern before page edits.
    const QString excludePath = repoDir.filePath(QStringLiteral(".git/info/exclude"));
    QVERIFY(writeTextFile(excludePath, "# Existing local comment\n*.keep\n"));

    gridlock::ui::PreferencesGitPage gitPage(repoDir.path());
    QCOMPARE(gitPage.resolvedExcludeFilePath(), QFileInfo(excludePath).canonicalFilePath());
    gitPage.addExcludePattern(QStringLiteral("*.local"));
    gitPage.addExcludePattern(QStringLiteral("build-debug/"));
    gitPage.addExcludePattern(QStringLiteral("*.local"));  // Duplicate must be ignored.
    gitPage.addExcludePattern(QStringLiteral("*.keep"));   // Already unmanaged in file.
    QVERIFY(gitPage.applyExcludesToCurrentRepo());

    QFile rf(excludePath);
    QVERIFY(rf.open(QIODevice::ReadOnly));
    const QByteArray written = rf.readAll();
    rf.close();
    const QString writtenStr = QString::fromUtf8(written);
    QVERIFY(!written.contains('\r'));
    QVERIFY(writtenStr.contains(QStringLiteral("# Existing local comment")));
    QCOMPARE(writtenStr.count(QStringLiteral("*.keep")), 1);
    QCOMPARE(writtenStr.count(QStringLiteral("*.local")), 1);
    QCOMPARE(writtenStr.count(QStringLiteral("build-debug/")), 1);

    // Tracked .gitignore must remain byte-for-byte untouched.
    QFile gif(gitignorePath);
    QVERIFY(gif.open(QIODevice::ReadOnly));
    QCOMPARE(gif.readAll(), origGitignore);
    gif.close();

    // Removing a pattern updates only the managed block and keeps unrelated comments/lines.
    auto* listW = gitPage.findChild<QListWidget*>(QStringLiteral("gitExcludePatternList"));
    QVERIFY(listW != nullptr);
    listW->clearSelection();
    for (int i = 0; i < listW->count(); ++i) {
      if (listW->item(i)->text() == QLatin1String("*.local")) {
        listW->item(i)->setSelected(true);
      }
    }
    gitPage.removeSelectedPatterns();
    QVERIFY(gitPage.applyExcludesToCurrentRepo());
    QVERIFY(rf.open(QIODevice::ReadOnly));
    const QString afterRemove = QString::fromUtf8(rf.readAll());
    rf.close();
    QVERIFY(afterRemove.contains(QStringLiteral("# Existing local comment")));
    QVERIFY(afterRemove.contains(QStringLiteral("*.keep")));
    QVERIFY(!afterRemove.contains(QStringLiteral("*.local")));
    QVERIFY(afterRemove.contains(QStringLiteral("build-debug/")));

    // 2. Nested subfolder and `.git` file (worktree with commondir) both resolve info/exclude
    //    and enable Apply to Current Repo.
    const QString nestedSub = repoDir.filePath(QStringLiteral("src/sub/deep"));
    QVERIFY(QDir().mkpath(nestedSub));
    gridlock::ui::PreferencesGitPage nestedPage(nestedSub);
    QCOMPARE(nestedPage.resolvedExcludeFilePath(), QFileInfo(excludePath).canonicalFilePath());
    auto* nestedApplyBtn = nestedPage.findChild<QPushButton*>(QStringLiteral("gitExcludeApplyRepoBtn"));
    QVERIFY(nestedApplyBtn && nestedApplyBtn->isEnabled());

    QTemporaryDir wtBase;
    QVERIFY(wtBase.isValid());
    const QString commonGit = wtBase.filePath(QStringLiteral("main.git"));
    const QString linkedGit = wtBase.filePath(QStringLiteral("main.git/worktrees/wt1"));
    const QString wtDir = wtBase.filePath(QStringLiteral("worktree_checkout"));
    QVERIFY(QDir().mkpath(linkedGit) && QDir().mkpath(wtDir));
    QVERIFY(writeTextFile(QDir(linkedGit).filePath(QStringLiteral("commondir")), "../..\n"));
    QVERIFY(writeTextFile(QDir(wtDir).filePath(QStringLiteral(".git")),
                          QStringLiteral("gitdir: %1\n").arg(linkedGit).toUtf8()));
    gridlock::ui::PreferencesGitPage wtPage(wtDir);
    const QString expectedWtExclude =
        QDir(QFileInfo(commonGit).canonicalFilePath()).filePath(QStringLiteral("info/exclude"));
    QCOMPARE(wtPage.resolvedExcludeFilePath(), expectedWtExclude);
    auto* wtApplyBtn = wtPage.findChild<QPushButton*>(QStringLiteral("gitExcludeApplyRepoBtn"));
    QVERIFY(wtApplyBtn && wtApplyBtn->isEnabled());

    // 3. Non-repo directory disables Apply to Current Repo with explanatory tooltip.
    gridlock::ui::PreferencesGitPage noRepoPage(nonRepoDir.path());
    QVERIFY(noRepoPage.resolvedExcludeFilePath().isEmpty());
    auto* applyRepoBtn = noRepoPage.findChild<QPushButton*>(QStringLiteral("gitExcludeApplyRepoBtn"));
    QVERIFY(applyRepoBtn && !applyRepoBtn->isEnabled() && !applyRepoBtn->toolTip().isEmpty());
    QVERIFY(!noRepoPage.applyExcludesToCurrentRepo());

    // 4. PreferencesDialog forwards MainWindow's effective workspace directory (including nested
    //    subfolders) into Preferences -> Git without leaving stale empty paths.
    {
      gridlock::ui::MainWindow mw;
      QVERIFY(mw.switchWorkspaceDirectory(nestedSub));
      gridlock::ui::PreferencesDialog hostPrefs(&mw, true, 14);
      hostPrefs.selectCategoryPage(14);
      auto* page = hostPrefs.findChild<gridlock::ui::PreferencesGitPage*>(
          QStringLiteral("PreferencesGitPage"));
      QVERIFY(page != nullptr);
      QCOMPARE(page->resolvedExcludeFilePath(), QFileInfo(excludePath).canonicalFilePath());
      auto* hostApplyBtn = page->findChild<QPushButton*>(QStringLiteral("gitExcludeApplyRepoBtn"));
      QVERIFY(hostApplyBtn && hostApplyBtn->isEnabled());
    }

    // 3. PreferencesDialog shows Git and Refactor pages, renders cleanly in Dark/Light themes,
    //    and persists settings across dialog restarts.
    auto& tm = gridlock::core::ThemeManager::instance();
    const QString origTheme =
        tm.activeThemeId().isEmpty() ? QStringLiteral("gridlock_slate") : tm.activeThemeId();
    auto restoreTheme = qScopeGuard([&tm, origTheme]() { tm.setTheme(origTheme); });
    static const QRegularExpression kPlaceholderRe(QStringLiteral("%[0-9]"));

    gridlock::ui::PreferencesDialog prefs(nullptr, false, 0);
    QTreeWidget* catTree = prefs.categoryTree();
    QVERIFY(catTree != nullptr);
    QVERIFY(!catTree->accessibleName().isEmpty());
    bool foundRefactor = false;
    bool foundGit = false;
    for (int i = 0; i < catTree->topLevelItemCount(); ++i) {
      QTreeWidgetItem* it = catTree->topLevelItem(i);
      if (!it) continue;
      if (it->data(0, Qt::UserRole).toInt() == 13 && it->text(0) == QLatin1String("Refactor")) {
        foundRefactor = true;
        QVERIFY(!it->icon(0).isNull());
      }
      if (it->data(0, Qt::UserRole).toInt() == 14 && it->text(0) == QLatin1String("Git")) {
        foundGit = true;
        QVERIFY(!it->icon(0).isNull());
      }
    }
    QVERIFY(foundRefactor && foundGit);

    for (const QString& themeId : {QStringLiteral("gridlock_slate"), QStringLiteral("one_light")}) {
      tm.setTheme(themeId);
      QApplication::processEvents();
      prefs.selectCategoryPage(13);
      prefs.selectCategoryPage(14);
      QVERIFY(!prefs.styleSheet().contains(kPlaceholderRe));
      QVERIFY(!catTree->styleSheet().contains(kPlaceholderRe));
      auto* exList = prefs.gitPage()->findChild<QListWidget*>(QStringLiteral("gitExcludePatternList"));
      QVERIFY(exList && !exList->styleSheet().contains(kPlaceholderRe));
    }

    auto* refPage = prefs.refactorPage();
    auto* gitTab = prefs.gitPage();
    QVERIFY(refPage && gitTab);
    refPage->findChild<QCheckBox*>(QStringLiteral("refactorAlwaysPreviewCheck"))->setChecked(true);
    refPage->findChild<QCheckBox*>(QStringLiteral("refactorExplicitCtorCheck"))->setChecked(false);
    auto* modeCombo = refPage->findChild<QComboBox*>(QStringLiteral("refactorSpecialMembersModeCombo"));
    modeCombo->setCurrentIndex(modeCombo->findData(QStringLiteral("stub")));
    refPage->findChild<QCheckBox*>(QStringLiteral("refactorPreferSpaceshipCheck"))->setChecked(false);
    auto* placeCombo = refPage->findChild<QComboBox*>(QStringLiteral("refactorExtractPlacementCombo"));
    placeCombo->setCurrentIndex(placeCombo->findData(QStringLiteral("inline_method")));
    gitTab->addExcludePattern(QStringLiteral("*.scratch"));
    prefs.apply();

    gridlock::ui::PreferencesDialog reloaded(nullptr, false, 13);
    QVERIFY(reloaded.refactorPage()->alwaysShowPreview());
    QVERIFY(!reloaded.refactorPage()->explicitSingleArgConstructor());
    QCOMPARE(reloaded.refactorPage()->defaultSpecialMembersMode(), QStringLiteral("stub"));
    QVERIFY(!reloaded.refactorPage()->preferCpp20Spaceship());
    QCOMPARE(reloaded.refactorPage()->extractDefaultPlacement(), QStringLiteral("inline_method"));
    QVERIFY(reloaded.gitPage()->localExcludePatterns().contains(QStringLiteral("*.scratch")));
  }

  void testDetachedFindInFilesSearchesWorkspaceWithoutShortcut() {
    QTemporaryDir cfgDir;
    QTemporaryDir wsDir;
    QVERIFY(cfgDir.isValid() && wsDir.isValid());
    ScopedEnvGuard cfgEnv("GRIDLOCK_TEST_CONFIG_DIR", cfgDir.path().toUtf8());

    const QString tutFile = wsDir.filePath(QStringLiteral("tutorial/inspection_demo.cpp"));
    QVERIFY(writeTextFile(
        tutFile,
        "// Tutorial fixture\nint main() {\n  // Set a breakpoint on this line\n  return 0;\n}\n"));

    gridlock::ui::MainWindow mw;
    mw.resize(1280, 820);
    mw.show();
    QApplication::processEvents();

    // Switch workspace while Find in Files is still lazy (not materialized yet).
    QVERIFY(mw.switchWorkspaceDirectory(wsDir.path()));
    QVERIFY(mw.openFileAtLine(tutFile, 3, 1));
    QApplication::processEvents();

    // Pop out Find in Files directly via DetachablePaneHost without Ctrl+Shift+F.
    auto* ctrl = mw.findChild<gridlock::ui::PaneLayoutController*>();
    QVERIFY(ctrl != nullptr);
    QVERIFY(ctrl->popOutPane(QStringLiteral("search.find_in_files")).value(QStringLiteral("ok")).toBool());
    QApplication::processEvents();

    auto* host = ctrl->paneHost(QStringLiteral("search.find_in_files"));
    QVERIFY(host != nullptr && host->isFloating());

    auto* findDock = const_cast<gridlock::ui::FindInFilesDockWidget*>(
        static_cast<const gridlock::ui::MainWindow&>(mw).findInFilesDock());
    QVERIFY2(findDock != nullptr, "Floating search.find_in_files must materialize FindInFilesDockWidget");
    QVERIFY2(!findDock->workspaceRoot().isEmpty(),
             "Lazily materialized FindInFilesDockWidget must resolve active workspace root");

    auto* queryEdit = findDock->findChild<QLineEdit*>(QStringLiteral("findInFilesQueryEdit"));
    auto* findBtn = findDock->findChild<QPushButton*>(QStringLiteral("findInFilesSearchBtn"));
    auto* statusLbl = findDock->findChild<QLabel*>(QStringLiteral("findInFilesStatusLabel"));
    auto* tree = findDock->findChild<QTreeWidget*>(QStringLiteral("findInFilesResultsTree"));
    QVERIFY(queryEdit && findBtn && statusLbl && tree);

    queryEdit->setText(QStringLiteral("breakpoint"));
    findBtn->click();
    QTRY_VERIFY_WITH_TIMEOUT(tree->topLevelItemCount() >= 1, 3000);
    QCOMPARE(statusLbl->text(), QStringLiteral("1 matches in 1 files"));

    // A completed zero-match search must replace the initial empty-state prompt.
    queryEdit->setText(QStringLiteral("definitely_nonexistent_token_xyz"));
    findBtn->click();
    QTRY_COMPARE_WITH_TIMEOUT(statusLbl->text(), QStringLiteral("0 matches in 0 files"), 3000);
    QCOMPARE(tree->topLevelItemCount(), 0);
    QVERIFY2(tree->property("emptyStateText").toString().contains(QStringLiteral("No matches found")),
             qPrintable(QStringLiteral("Unexpected emptyStateText: %1")
                            .arg(tree->property("emptyStateText").toString())));
  }
};

QTEST_MAIN(TestGitDetachablePanes)
#include "test_git_detachable_panes.moc"
