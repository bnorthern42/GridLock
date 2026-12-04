/**
 * @file test_ui_plugin_playground.cpp
 * @brief Substantive live UI & integration tests for the opt-in `-Dplugin_playground=true`
 *        Plugin Playground: 4th `PLAYGROUND` sidebar tab, full-width Lua/C99 editor tabs with
 *        right-click reload, zero `~/.config/gridlock` pollution, C99 compile-and-reload,
 *        live Lua eval/unload, and error routing to `BuildDiagnosticsDockWidget`.
 */

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QFileInfo>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest/QtTest>

#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/plugins/PluginHostBridge.hpp"
#include "../../src/core/plugins/loader/PluginManager.hpp"
#include "../../src/core/plugins/playground/PluginPlaygroundRunner.hpp"
#include "../../src/core/plugins/ui_surfaces/DeclarativeUiRegistry.hpp"
#include "../../src/core/plugins/ui_surfaces/PluginCanvasWidget.hpp"
#include "../../src/ui/EditorTabManager.hpp"
#include "../../src/ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/editor/EditorSyntaxHighlighter.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"
#include "../../src/ui/widgets/plugins/PluginPlaygroundSidebarWidget.hpp"

class TestPluginPlaygroundUi : public QObject {
  Q_OBJECT

 private slots:
  void testSidebarTabContextMenuLiveReloadErrorRoutingAndCleanUnload() {
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadCfgEnv = qEnvironmentVariableIsSet("GRIDLOCK_CONFIG_DIR");
    const QByteArray prevCfgEnv = qgetenv("GRIDLOCK_CONFIG_DIR");
    qputenv("GRIDLOCK_CONFIG_DIR", isoCfgDir.path().toUtf8());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(isoCfgDir.path());
    auto restore = qScopeGuard([&]() {
      gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
      if (hadCfgEnv) qputenv("GRIDLOCK_CONFIG_DIR", prevCfgEnv);
      else qunsetenv("GRIDLOCK_CONFIG_DIR");
    });

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();

    // 1. Left sidebar exposes 4th `PLAYGROUND` tab alongside `FILES`, `SYMBOLS`, and `STRINGS`.
    auto* explorer = mw.findChild<gridlock::ui::ProjectExplorerWidget*>();
    QVERIFY(explorer != nullptr);
    auto* filesBtn = explorer->findChild<QPushButton*>(QStringLiteral("explorerFilesModeBtn"));
    auto* symsBtn = explorer->findChild<QPushButton*>(QStringLiteral("explorerSymbolsModeBtn"));
    auto* strsBtn = explorer->findChild<QPushButton*>(QStringLiteral("explorerStringsModeBtn"));
    auto* pgBtn = explorer->findChild<QPushButton*>(QStringLiteral("explorerPlaygroundModeBtn"));
    QVERIFY(filesBtn != nullptr && symsBtn != nullptr && strsBtn != nullptr);
    QVERIFY2(pgBtn != nullptr && pgBtn->text() == QStringLiteral("PLAYGROUND"),
             "Left sidebar must expose PLAYGROUND 4th tab when -Dplugin_playground=true");

    pgBtn->click();
    QApplication::processEvents();
    auto* sidebar = explorer->findChild<gridlock::ui::PluginPlaygroundSidebarWidget*>();
    QVERIFY2(sidebar != nullptr, "PluginPlaygroundSidebarWidget must mount inside ProjectExplorerWidget");
    QVERIFY(sidebar->templateCount() >= 4);

    // 2. Selecting a starter Lua template opens a full-width `.lua` editor tab with Lua syntax highlighting
    //    and right-click tab context menu `"Reload Playground Plugin"`.
    QVERIFY(sidebar->openTemplateByIndex(0));
    QApplication::processEvents();
    auto* tabMgr = mw.editorTabManager();
    QVERIFY(tabMgr != nullptr);
    auto* activeView = tabMgr->currentSourceCodeView();
    QVERIFY(activeView != nullptr);
    QVERIFY(activeView->currentFile().endsWith(QStringLiteral(".lua")));
    QVERIFY(activeView->property("isPlaygroundTab").toBool());
    QCOMPARE(gridlock::ui::EditorSyntaxHighlighter::detectLanguageForFile(activeView->currentFile()),
             gridlock::ui::EditorSyntaxHighlighter::LanguageMode::Lua);

    QMenu tabMenu;
    tabMgr->populateTabBarContextMenu(&tabMenu, tabMgr->primaryTabWidget(), tabMgr->currentIndex());
    auto* reloadAct = tabMenu.findChild<QAction*>(QStringLiteral("tabActionReloadPlaygroundPlugin"));
    auto* unloadAct = tabMenu.findChild<QAction*>(QStringLiteral("tabActionUnloadPlaygroundPlugin"));
    QVERIFY2(reloadAct != nullptr && reloadAct->text().contains(QStringLiteral("Reload Playground Plugin")),
             "Playground tab context menu must expose 'Reload Playground Plugin'");
    QVERIFY(unloadAct != nullptr);

    auto* bridge = mw.pluginManager()->hostBridge();
    QVERIFY(bridge != nullptr);
    auto* buildDock = mw.findChild<gridlock::ui::BuildDiagnosticsDockWidget*>();
    QVERIFY(buildDock != nullptr);

#ifdef GRIDLOCK_PLAYGROUND_LUA_SO
    // 3. Live Lua reload activates buffer/command in PluginHostBridge WITHOUT writing to config-dir/plugins/.
    activeView->setPlainText(QStringLiteral(
        "local b = gl.buf.open_buffer('gridlock://pg-live', 'PG Live', { readonly = true, scratch = true })\n"
        "gl.buf.set_lines(b, 0, -1, { 'hello from live playground' })\n"
        "gl.keymap.register_command('pg.hello', 'PG: Hello', function() gl.api.log('info', 'pg_ran') end)\n"));
    reloadAct->trigger();
    QApplication::processEvents();

    QVERIFY2(bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://pg-live")) != GRIDLOCK_INVALID_BUF_ID,
             "Reload Playground Plugin must execute Lua buffer live");
    QVERIFY(!QFileInfo::exists(isoCfgDir.filePath(QStringLiteral("plugins"))));
    QVERIFY(!QFileInfo::exists(isoCfgDir.filePath(QStringLiteral("init.lua"))));

    // 4. Lua syntax error routes File | Line | Message into BuildDiagnosticsDockWidget & playground log.
    activeView->setPlainText(QStringLiteral(
        "local x = 1\n"
        "local y = 2\n"
        "function broken(\n"));
    reloadAct->trigger();
    QApplication::processEvents();

    bool foundLuaDiag = false;
    for (const auto& d : buildDock->diagnostics()) {
      if (d.line >= 3 && d.severity == gridlock::core::DiagnosticSeverity::Error) {
        foundLuaDiag = true;
        break;
      }
    }
    QVERIFY2(foundLuaDiag, "Lua syntax error in playground must route into BuildDiagnosticsDockWidget");
    QVERIFY(!sidebar->logText().trimmed().isEmpty());

    // 5. Unload sweeps all playground buffers/commands cleanly.
    unloadAct->trigger();
    QApplication::processEvents();
    QCOMPARE(bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://pg-live")), GRIDLOCK_INVALID_BUF_ID);
#endif

    // 6. C99 template compile-and-reload + compiler error routing into BuildDiagnosticsDockWidget.
    QVERIFY(sidebar->openTemplateByIndex(5));  // Custom SparseMatrix Visualizer (C99)
    QApplication::processEvents();
    auto* cView = tabMgr->currentSourceCodeView();
    QVERIFY(cView != nullptr && cView->currentFile().endsWith(QStringLiteral(".c")));
    QMenu cMenu;
    tabMgr->populateTabBarContextMenu(&cMenu, tabMgr->primaryTabWidget(), tabMgr->currentIndex());
    auto* cReloadAct = cMenu.findChild<QAction*>(QStringLiteral("tabActionReloadPlaygroundPlugin"));
    auto* cUnloadAct = cMenu.findChild<QAction*>(QStringLiteral("tabActionUnloadPlaygroundPlugin"));
    QVERIFY(cReloadAct != nullptr && cUnloadAct != nullptr);

    cReloadAct->trigger();
    QApplication::processEvents();
    const auto fmt = bridge->typeVisualizerBridge()->evaluate(
        0, QStringLiteral("M"), QStringLiteral("M"), QStringLiteral("SparseMatrix"),
        QStringLiteral("{rows = 12, cols = 12, nnz = 36}"));
    QVERIFY2(fmt.matched, "Compiled C99 playground plugin must register live type visualizer");
    QVERIFY(fmt.summary.contains(QStringLiteral("12")));
    QVERIFY(!QFileInfo::exists(isoCfgDir.filePath(QStringLiteral("plugins"))));

    // Deliberate C99 compile error on line 2 routes into BuildDiagnosticsDockWidget!
    cView->setPlainText(QStringLiteral(
        "#include \"gridlock/plugin_api.h\"\n"
        "int broken_syntax = ;\n"));
    cReloadAct->trigger();
    QApplication::processEvents();
    bool foundC99Diag = false;
    for (const auto& d : buildDock->diagnostics()) {
      if (d.line == 2 && d.severity == gridlock::core::DiagnosticSeverity::Error) {
        foundC99Diag = true;
        break;
      }
    }
    QVERIFY2(foundC99Diag, "C99 compile error in playground must route line 2 into BuildDiagnosticsDockWidget");

    cUnloadAct->trigger();
    QApplication::processEvents();
    QVERIFY(!bridge->typeVisualizerBridge()->evaluate(
        0, QStringLiteral("M"), QStringLiteral("M"), QStringLiteral("SparseMatrix"),
        QStringLiteral("{rows = 12, cols = 12, nnz = 36}")).matched);
  }

  void testExecutionLogClearButtonAutoClearAndContextMenu() {
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadCfgEnv = qEnvironmentVariableIsSet("GRIDLOCK_CONFIG_DIR");
    const QByteArray prevCfgEnv = qgetenv("GRIDLOCK_CONFIG_DIR");
    qputenv("GRIDLOCK_CONFIG_DIR", isoCfgDir.path().toUtf8());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(isoCfgDir.path());
    auto restore = qScopeGuard([&]() {
      gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
      if (hadCfgEnv) qputenv("GRIDLOCK_CONFIG_DIR", prevCfgEnv);
      else qunsetenv("GRIDLOCK_CONFIG_DIR");
    });

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();

    auto* explorer = mw.findChild<gridlock::ui::ProjectExplorerWidget*>();
    QVERIFY(explorer != nullptr);
    auto* pgBtn = explorer->findChild<QPushButton*>(QStringLiteral("explorerPlaygroundModeBtn"));
    QVERIFY(pgBtn != nullptr);
    pgBtn->click();
    QApplication::processEvents();

    auto* sidebar = explorer->findChild<gridlock::ui::PluginPlaygroundSidebarWidget*>();
    QVERIFY(sidebar != nullptr);

    auto* clearBtn = sidebar->findChild<QAbstractButton*>(QStringLiteral("playgroundClearLogButton"));
    auto* autoClearCheck = sidebar->findChild<QCheckBox*>(QStringLiteral("playgroundAutoClearCheck"));
    auto* reloadBtn = sidebar->findChild<QPushButton*>(QStringLiteral("playgroundReloadBtn"));
    QVERIFY2(clearBtn != nullptr, "Playground Execution Log header must expose playgroundClearLogButton");
    QVERIFY2(autoClearCheck != nullptr && autoClearCheck->isChecked(),
             "playgroundAutoClearCheck must exist and be checked by default");
    QVERIFY(reloadBtn != nullptr);

    // 1. Appending log entries populates log, and clicking Clear empties it completely.
    sidebar->appendLog(QStringLiteral("stale error line 1"), true);
    sidebar->appendLog(QStringLiteral("stale info line 2"), false);
    QVERIFY(sidebar->logText().contains(QStringLiteral("stale error line 1")));
    clearBtn->click();
    QApplication::processEvents();
    QVERIFY2(sidebar->logText().isEmpty(), "Clicking playgroundClearLogButton must clear the execution log");

    // 2. With Clear on Reload checked, Run / Reload clears stale lines before logging the new result.
    QVERIFY(sidebar->openTemplateByIndex(3));  // C99 SparseMatrix template
    QApplication::processEvents();
    sidebar->appendLog(QStringLiteral("STALE_PREVIOUS_RUN_ERROR"), true);
    QVERIFY(sidebar->logText().contains(QStringLiteral("STALE_PREVIOUS_RUN_ERROR")));
    reloadBtn->click();
    QApplication::processEvents();
    QVERIFY2(!sidebar->logText().contains(QStringLiteral("STALE_PREVIOUS_RUN_ERROR")),
             "Run / Reload with Clear on Reload checked must clear stale previous-run lines");
    QVERIFY(!sidebar->logText().trimmed().isEmpty());

    // 3. Unchecking Clear on Reload preserves prior lines across reload.
    autoClearCheck->setChecked(false);
    sidebar->appendLog(QStringLiteral("KEEP_THIS_LINE"), false);
    reloadBtn->click();
    QApplication::processEvents();
    QVERIFY2(sidebar->logText().contains(QStringLiteral("KEEP_THIS_LINE")),
             "Unchecked Clear on Reload must preserve prior log lines");

    // 4. Direct clearExecutionLog() empties the log.
    sidebar->clearExecutionLog();
    QVERIFY(sidebar->logText().isEmpty());
  }

  void testFloatingCanvasPopupDestroyOnUnloadAndBuildRunWithPlaygroundOpen() {
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadCfgEnv = qEnvironmentVariableIsSet("GRIDLOCK_CONFIG_DIR");
    const QByteArray prevCfgEnv = qgetenv("GRIDLOCK_CONFIG_DIR");
    qputenv("GRIDLOCK_CONFIG_DIR", isoCfgDir.path().toUtf8());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(isoCfgDir.path());
    auto restore = qScopeGuard([&]() {
      gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
      if (hadCfgEnv) qputenv("GRIDLOCK_CONFIG_DIR", prevCfgEnv);
      else qunsetenv("GRIDLOCK_CONFIG_DIR");
    });

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();

    auto* explorer = mw.findChild<gridlock::ui::ProjectExplorerWidget*>();
    auto* tabMgr = mw.editorTabManager();
    QVERIFY(explorer != nullptr && tabMgr != nullptr);

    auto* pgBtn = explorer->findChild<QPushButton*>(QStringLiteral("explorerPlaygroundModeBtn"));
    QVERIFY(pgBtn != nullptr);
    pgBtn->click();
    QApplication::processEvents();

    auto* sidebar = explorer->findChild<gridlock::ui::PluginPlaygroundSidebarWidget*>();
    QVERIFY(sidebar != nullptr);
    QVERIFY(sidebar->openTemplateByIndex(0));
    QApplication::processEvents();

    auto* pgView = tabMgr->currentSourceCodeView();
    QVERIFY(pgView != nullptr && pgView->property("isPlaygroundTab").toBool());

#ifdef GRIDLOCK_PLAYGROUND_LUA_SO
    pgView->setPlainText(QStringLiteral(
        "local cid = gl.ui.create_canvas('Stack Memory Inspector', 'popup')\n"
        "gl.ui.canvas_draw(cid, {\n"
        "  { type = 'rect', x0 = 20, y0 = 30, x1 = 120, y1 = 80, rgba = 0x50FA7BFF, filled = true },\n"
        "  { op = 'text', x0 = 25, y0 = 50, text = 'RSP', rgba = 0xF8F8F2FF },\n"
        "})\n"));
    // Mark playground tab modified as if user typed in it!
    pgView->document()->setModified(true);

    auto* reloadBtn = sidebar->findChild<QPushButton*>(QStringLiteral("playgroundReloadBtn"));
    auto* unloadBtn = sidebar->findChild<QPushButton*>(QStringLiteral("playgroundUnloadBtn"));
    QVERIFY(reloadBtn != nullptr && unloadBtn != nullptr);
    reloadBtn->click();
    QApplication::processEvents();

    auto* floatDlg = mw.findChild<QDialog*>(QStringLiteral("pluginFloatingPanel_lua.canvas.stack_memory_inspector"));
    QVERIFY2(floatDlg != nullptr && floatDlg->isVisible(),
             "Floating canvas popup must be visible after Lua playground reload");
    QVERIFY2(QApplication::activePopupWidget() == nullptr,
             "Floating canvas must use non-modal Qt::Tool window, never Qt::Popup");
    QVERIFY(floatDlg->windowFlags() & Qt::Tool);
    QVERIFY(floatDlg->windowFlags() & Qt::WindowCloseButtonHint);
    auto* hdrBar = floatDlg->findChild<QWidget*>(QStringLiteral("floatingPanelHeaderBar"));
    auto* closeBtn = floatDlg->findChild<QToolButton*>(QStringLiteral("floatingPanelCloseButton"));
    QVERIFY(hdrBar != nullptr && closeBtn != nullptr);
    QVERIFY2(closeBtn->geometry().right() <= hdrBar->rect().right() - 8,
             qPrintable(QStringLiteral("closeBtn right=%1 too close to hdrBar right=%2")
                            .arg(closeBtn->geometry().right()).arg(hdrBar->rect().right())));
    QVERIFY2(closeBtn->width() >= 22 && closeBtn->height() >= 22,
             qPrintable(QStringLiteral("closeBtn size %1x%2 too small").arg(closeBtn->width()).arg(closeBtn->height())));
    QVERIFY2(closeBtn->styleSheet().contains(QStringLiteral("padding: 0px")),
             "floatingPanelCloseButton must use padding: 0px so the close glyph is never clipped");

    // Build must still succeed for inspection_demo.cpp even while modified playground tab + floating canvas are open!
    QVERIFY2(mw.buildTargetWorkflow(),
             "Build toolbar action must NOT abort when a modified playground tab or floating canvas is open");
    if (auto* buildDock = mw.buildDiagnosticsDock(); buildDock && buildDock->isBuildRunning()) {
      QSignalSpy buildSpy(buildDock, &gridlock::ui::BuildDiagnosticsDockWidget::buildFinished);
      QVERIFY(buildSpy.wait(15000));
    }

    // Clicking Unload must immediately hide, close, and destroy the floating canvas dialog.
    unloadBtn->click();
    QApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY2(mw.findChild<QDialog*>(QStringLiteral("pluginFloatingPanel_lua.canvas.stack_memory_inspector")) == nullptr,
             "Clicking Unload must completely destroy the floating canvas dialog");

    // Clicking Build after Unload must also succeed for inspection_demo.cpp.
    QVERIFY(mw.buildTargetWorkflow());
    if (auto* buildDock = mw.buildDiagnosticsDock(); buildDock && buildDock->isBuildRunning()) {
      QSignalSpy buildSpy(buildDock, &gridlock::ui::BuildDiagnosticsDockWidget::buildFinished);
      QVERIFY(buildSpy.wait(15000));
    }
#endif
  }

  void testBlankScratchpadsAndPlaygroundSaveCtrlSRoundTrip() {
    QTemporaryDir isoCfgDir;
    QTemporaryDir saveDir;
    QVERIFY(isoCfgDir.isValid() && saveDir.isValid());
    const bool hadCfgEnv = qEnvironmentVariableIsSet("GRIDLOCK_CONFIG_DIR");
    const QByteArray prevCfgEnv = qgetenv("GRIDLOCK_CONFIG_DIR");
    qputenv("GRIDLOCK_CONFIG_DIR", isoCfgDir.path().toUtf8());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(isoCfgDir.path());
    auto restore = qScopeGuard([&]() {
      gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
      if (hadCfgEnv) qputenv("GRIDLOCK_CONFIG_DIR", prevCfgEnv);
      else qunsetenv("GRIDLOCK_CONFIG_DIR");
    });

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();

    auto* explorer = mw.findChild<gridlock::ui::ProjectExplorerWidget*>();
    auto* tabMgr = mw.editorTabManager();
    QVERIFY(explorer != nullptr && tabMgr != nullptr);
    auto* pgBtn = explorer->findChild<QPushButton*>(QStringLiteral("explorerPlaygroundModeBtn"));
    QVERIFY(pgBtn != nullptr);
    pgBtn->click();
    QApplication::processEvents();

    auto* sidebar = explorer->findChild<gridlock::ui::PluginPlaygroundSidebarWidget*>();
    QVERIFY(sidebar != nullptr);
    auto* list = sidebar->findChild<QListWidget*>(QStringLiteral("playgroundTemplateList"));
    auto* saveBtn = sidebar->findChild<QPushButton*>(QStringLiteral("playgroundSaveFileButton"));
    QVERIFY(list != nullptr);
    QVERIFY2(saveBtn != nullptr, "PluginPlaygroundSidebarWidget must expose playgroundSaveFileButton");
    QVERIFY(list->count() >= 6);
    QCOMPARE(list->item(0)->text(), QStringLiteral("Blank Scratchpad (Lua)"));
    QCOMPARE(list->item(1)->text(), QStringLiteral("Blank Plugin (C99)"));

    // 1. Open Blank Plugin (C99) -> .c tab, and Blank Scratchpad (Lua) -> .lua tab.
    QVERIFY(sidebar->openTemplateByIndex(1));
    QApplication::processEvents();
    auto* cScratch = tabMgr->currentSourceCodeView();
    QVERIFY(cScratch != nullptr && cScratch->currentFile().endsWith(QStringLiteral(".c")));
    QVERIFY(cScratch->toPlainText().contains(QStringLiteral("gridlock_plugin_init")));

    QVERIFY(sidebar->openTemplateByIndex(0));
    QApplication::processEvents();
    auto* luaScratch = tabMgr->currentSourceCodeView();
    QVERIFY(luaScratch != nullptr && luaScratch->currentFile().endsWith(QStringLiteral(".lua")));
    const QString originalScratchText = luaScratch->toPlainText();

    // 2. Context menu exposes Save Playground As...
    QMenu tabMenu;
    tabMgr->populateTabBarContextMenu(&tabMenu, tabMgr->primaryTabWidget(), tabMgr->currentIndex());
    QVERIFY2(tabMenu.findChild<QAction*>(QStringLiteral("tabActionSavePlaygroundAs")) != nullptr,
             "Playground tab context menu must expose Save Playground As...");

    // 3. Save to explicit disk path, clear dirty flag, and update via Ctrl+S (actionSaveSourceFile).
    const QString savedLuaPath = saveDir.filePath(QStringLiteral("my_scratch.lua"));
    luaScratch->setPlainText(QStringLiteral("gl.api.log('info', 'saved_v1')\n"));
    luaScratch->document()->setModified(true);
    QVERIFY(luaScratch->document()->isModified());
    QVERIFY(tabMgr->savePlaygroundBuffer(luaScratch, false, savedLuaPath));
    QVERIFY(!luaScratch->document()->isModified());
    {
      QFile f(savedLuaPath);
      QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
      QCOMPARE(QString::fromUtf8(f.readAll()), QStringLiteral("gl.api.log('info', 'saved_v1')\n"));
    }

    // Mutate again and trigger File -> Save (Ctrl+S action) -> writes in place to bound path!
    auto* saveAct = mw.findChild<QAction*>(QStringLiteral("actionSaveSourceFile"));
    QVERIFY(saveAct != nullptr);
    luaScratch->setPlainText(QStringLiteral("gl.api.log('info', 'saved_v2')\n"));
    luaScratch->document()->setModified(true);
    QVERIFY(luaScratch->document()->isModified());
    saveAct->trigger();
    QApplication::processEvents();
    QVERIFY(!luaScratch->document()->isModified());
    {
      QFile f(savedLuaPath);
      QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
      QCOMPARE(QString::fromUtf8(f.readAll()), QStringLiteral("gl.api.log('info', 'saved_v2')\n"));
    }

    // Built-in Blank Scratchpad preset remains unchanged when re-opened after closing.
    const int curIdx = tabMgr->primaryTabWidget()->indexOf(luaScratch);
    tabMgr->primaryTabWidget()->setCurrentIndex(curIdx);
    QVERIFY(tabMgr->closeTabInPane(tabMgr->primaryTabWidget(), curIdx));
    QVERIFY(sidebar->openTemplateByIndex(0));
    QApplication::processEvents();
    QCOMPARE(tabMgr->currentSourceCodeView()->toPlainText(), originalScratchText);
  }

  void testFloatingCanvasClickKeyInputAndNormalKeymapPriority() {
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadCfgEnv = qEnvironmentVariableIsSet("GRIDLOCK_CONFIG_DIR");
    const QByteArray prevCfgEnv = qgetenv("GRIDLOCK_CONFIG_DIR");
    qputenv("GRIDLOCK_CONFIG_DIR", isoCfgDir.path().toUtf8());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(isoCfgDir.path());
    auto restore = qScopeGuard([&]() {
      gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
      if (hadCfgEnv) qputenv("GRIDLOCK_CONFIG_DIR", prevCfgEnv);
      else qunsetenv("GRIDLOCK_CONFIG_DIR");
    });

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();
    auto* explorer = mw.findChild<gridlock::ui::ProjectExplorerWidget*>();
    auto* tabMgr = mw.editorTabManager();
    QVERIFY(explorer != nullptr && tabMgr != nullptr);
    auto* sidebar = explorer->findChild<gridlock::ui::PluginPlaygroundSidebarWidget*>();
    QVERIFY(sidebar != nullptr);
    QVERIFY(sidebar->openTemplateByIndex(0));
    QApplication::processEvents();

    auto* pgView = tabMgr->currentSourceCodeView();
    QVERIFY(pgView != nullptr);
#ifdef GRIDLOCK_PLAYGROUND_LUA_SO
    pgView->setPlainText(QStringLiteral(
        "local cid = gl.ui.create_canvas('Game Canvas', 'popup')\n"
        "gl.ui.canvas_draw(cid, { { type = 'rect', x = 0, y = 0, w = 200, h = 200, color = 0x222222FF, filled = true } })\n"
        "gl.ui.canvas_on_click(cid, function(ev)\n"
        "  gl.ui.set_status_segment('pg_cv_click', string.format('%d', ev.button))\n"
        "end)\n"
        "gl.ui.canvas_on_key(cid, function(ev)\n"
        "  gl.ui.set_status_segment('pg_cv_key', ev.key)\n"
        "end)\n"
        "gl.keymap.register_command('pg.test_h', 'Test H', function()\n"
        "  gl.ui.set_status_segment('pg_km_h', 'HIT')\n"
        "end)\n"
        "gl.keymap.set('normal', 'h', 'pg.test_h')\n"));
    auto* reloadBtn = sidebar->findChild<QPushButton*>(QStringLiteral("playgroundReloadBtn"));
    auto* unloadBtn = sidebar->findChild<QPushButton*>(QStringLiteral("playgroundUnloadBtn"));
    QVERIFY(reloadBtn && unloadBtn);
    reloadBtn->click();
    QApplication::processEvents();

    auto* floatDlg = mw.findChild<QDialog*>(QStringLiteral("pluginFloatingPanel_lua.canvas.game_canvas"));
    QVERIFY(floatDlg != nullptr && floatDlg->isVisible());
    auto* canvas = floatDlg->findChild<gridlock::core::plugins::PluginCanvasWidget*>();
    QVERIFY(canvas != nullptr);
    QCOMPARE(canvas->focusPolicy(), Qt::StrongFocus);

    const QPoint center = canvas->rect().center();
    QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, center);
    QApplication::processEvents();
    auto* uiReg = mw.pluginManager()->hostBridge()->uiRegistry();
    QVERIFY2(uiReg->statusSegment(QStringLiteral("pg_cv_click")).has_value() &&
                 uiReg->statusSegment(QStringLiteral("pg_cv_click"))->text == QLatin1String("1"),
             "Stationary left-click on PluginCanvasWidget must fire canvas_on_click");

    QTest::keyClick(canvas, Qt::Key_Left);
    QApplication::processEvents();
    QVERIFY2(uiReg->statusSegment(QStringLiteral("pg_cv_key")).has_value() &&
                 uiReg->statusSegment(QStringLiteral("pg_cv_key"))->text == QLatin1String("Left"),
             "Key press on focused PluginCanvasWidget must fire canvas_on_key");

    pgView->setEditorMode(GRIDLOCK_KEYMAP_MODE_NORMAL);
    QTest::keyClick(pgView, Qt::Key_H);
    QApplication::processEvents();
    QVERIFY2(uiReg->statusSegment(QStringLiteral("pg_km_h")).has_value() &&
                 uiReg->statusSegment(QStringLiteral("pg_km_h"))->text == QLatin1String("HIT"),
             "gl.keymap.set('normal', 'h', ...) must execute registered command in Normal mode");

    unloadBtn->click();
    QApplication::processEvents();
#endif
  }
};

QTEST_MAIN(TestPluginPlaygroundUi)
#include "test_ui_plugin_playground.moc"
