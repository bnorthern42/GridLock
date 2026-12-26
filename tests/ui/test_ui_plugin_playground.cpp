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
#include <QMenuBar>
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
#include "../../src/ui/views/CodeDiagnosticsPanel.hpp"
#include "../../src/ui/widgets/CaliperReportWidget.hpp"
#include "../../src/ui/widgets/caliper/CaliperProfilerView.hpp"
#include "../../src/services/editor/TreeSitterService.hpp"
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

    // 1. Left sidebar exposes `PLAYGROUND` tab alongside `FILES` (Symbols/Strings live in right SymbolsDock).
    auto* explorer = mw.findChild<gridlock::ui::ProjectExplorerWidget*>();
    QVERIFY(explorer != nullptr);
    auto* filesBtn = explorer->findChild<QPushButton*>(QStringLiteral("explorerFilesModeBtn"));
    auto* pgBtn = explorer->findChild<QPushButton*>(QStringLiteral("explorerPlaygroundModeBtn"));
    QVERIFY(filesBtn != nullptr);
    QVERIFY2(pgBtn != nullptr && pgBtn->text() == QStringLiteral("PLAYGROUND"),
             "Left sidebar must expose PLAYGROUND tab when -Dplugin_playground=true");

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
    QCOMPARE(gridlock::services::editor::TreeSitterService::detect_from_filename(
                 activeView->currentFile().toStdString()),
             gridlock::services::editor::EditorLanguage::Lua);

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
    pgView->setModified(true);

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
    QVERIFY2(closeBtn->geometry().right() <= hdrBar->rect().right() - hdrBar->contentsMargins().right(),
             qPrintable(QStringLiteral("closeBtn right=%1 exceeds hdrBar content right=%2")
                            .arg(closeBtn->geometry().right())
                            .arg(hdrBar->rect().right() - hdrBar->contentsMargins().right())));
    QVERIFY2(closeBtn->width() >= 22 && closeBtn->height() >= 22,
             qPrintable(QStringLiteral("closeBtn size %1x%2 too small").arg(closeBtn->width()).arg(closeBtn->height())));
    QVERIFY2(closeBtn->styleSheet().contains(QStringLiteral("padding: 0px")),
             "floatingPanelCloseButton must use padding: 0px so the close glyph is never clipped");

    // Build must still succeed for inspection_demo.cpp even while modified playground tab + floating canvas are open!
    auto& cfg = gridlock::core::ConfigManager::instance();
    cfg.loadConfig();
    cfg.trustWorkspace(QDir::currentPath());
    if (!cfg.workspacePath().isEmpty()) cfg.trustWorkspace(cfg.workspacePath());
    const QString activeTarget = mw.activeTargetSourcePath();
    if (!activeTarget.isEmpty()) {
      cfg.trustWorkspace(QFileInfo(activeTarget).absolutePath());
      const QString projRoot =
          gridlock::core::BuildProfileManager::resolveProjectRoot(activeTarget, cfg.workspacePath());
      if (!projRoot.isEmpty()) cfg.trustWorkspace(projRoot);
    }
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
    QVERIFY2(floatDlg->width() < mw.width() && floatDlg->height() < mw.height(),
             "Floating canvas popup must preserve explicit dimensions instead of expanding to full MainWindow size");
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

    // Verify ShortcutOverride intercepts Qt::Key_Escape when on_key is bound (even with a dialog underneath)
    // and delivers "Escape" to the Lua canvas_on_key callback.
    QDialog underDlg(&mw);
    underDlg.show();
    underDlg.setFocus();
    QApplication::processEvents();
    QKeyEvent escOverride(QEvent::ShortcutOverride, Qt::Key_Escape, Qt::NoModifier);
    QCoreApplication::sendEvent(canvas, &escOverride);
    QVERIFY2(escOverride.isAccepted(),
             "PluginCanvasWidget must accept QEvent::ShortcutOverride for Qt::Key_Escape when on_key is bound");
    QTest::keyClick(canvas, Qt::Key_Escape);
    QApplication::processEvents();
    QVERIFY2(uiReg->statusSegment(QStringLiteral("pg_cv_key")).has_value() &&
                 uiReg->statusSegment(QStringLiteral("pg_cv_key"))->text == QLatin1String("Escape"),
             "Escape key press on PluginCanvasWidget must reach Lua canvas_on_key handler");
    underDlg.close();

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

  void testAbiV20AndV21PlaygroundCompatAndHostSinkWiring() {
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
    auto* pm = mw.pluginManager();
    QVERIFY(pm != nullptr && pm->hostBridge() != nullptr);

    // 1. PluginPlaygroundRunner accepts both ABI v2.0 (0x00020000u) and v2.1 (0x00020001u) descriptors.
    gridlock::core::plugins::PluginPlaygroundRunner runner(pm);
    const QString v20Code = QStringLiteral(
        "#include <gridlock/plugin_api.h>\n"
        "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL\n"
        "gridlock_plugin_init(const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* out_desc) {\n"
        "  (void)host;\n"
        "  out_desc->api_version = 0x00020000u;\n"
        "  out_desc->struct_size = (uint32_t)sizeof(gridlock_plugin_descriptor_t);\n"
        "  out_desc->plugin_id_utf8 = \"pg.v20\";\n"
        "  out_desc->plugin_name_utf8 = \"PG v2.0\";\n"
        "  return GRIDLOCK_OK;\n"
        "}\n");
    QVERIFY2(runner.reloadBuffer(v20Code, QStringLiteral("playground://v20_compat.c")),
             "PluginPlaygroundRunner must accept ABI v2.0 (0x00020000u) descriptors");
    runner.unloadActive();

    const QString v21Code = QStringLiteral(
        "#include <gridlock/plugin_api.h>\n"
        "GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL\n"
        "gridlock_plugin_init(const gridlock_host_api_t* host, gridlock_plugin_descriptor_t* out_desc) {\n"
        "  (void)host;\n"
        "  out_desc->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
        "  out_desc->struct_size = (uint32_t)sizeof(gridlock_plugin_descriptor_t);\n"
        "  out_desc->plugin_id_utf8 = \"pg.v21\";\n"
        "  out_desc->plugin_name_utf8 = \"PG v2.1\";\n"
        "  return GRIDLOCK_OK;\n"
        "}\n");
    QVERIFY2(runner.reloadBuffer(v21Code, QStringLiteral("playground://v21_compat.c")),
             "PluginPlaygroundRunner must accept ABI v2.1 (0x00020001u) descriptors");
    runner.unloadActive();

    // 2. MainWindow sinks: set_file_diagnostics -> CodeDiagnosticsPanel and publish_profile_dataset -> CaliperProfilerView.
    auto* bridge = pm->hostBridge();
    gridlock::core::plugins::PluginBindingContext ctx{};
    ctx.bridge = bridge;
    ctx.numericPluginId = 901u;
    ctx.pluginId = QStringLiteral("tool.sink_test");
    const gridlock_host_api_t api = bridge->makeHostApi(&ctx);
    ctx.boundApi = &api;

    if (auto* diagPanel = mw.codeDiagnosticsPanel()) {
      gridlock_file_diagnostic_item_t item{};
      item.struct_size = static_cast<uint32_t>(sizeof(item));
      item.line = 12u;
      item.col = 3u;
      item.end_col = 9u;
      item.severity = GRIDLOCK_DIAG_ERROR;
      item.rank = 0;
      item.file_utf8 = "/tmp/unopened_archer_target.cpp";
      item.code_utf8 = "ARCHER-01";
      item.message_utf8 = "Race detected on rank 0";
      QCOMPARE(api.diag->set_file_diagnostics(api.host_ctx, "archer", &item, 1u), GRIDLOCK_OK);
      QApplication::processEvents();
      QVERIFY(diagPanel->errorCount() >= 1);
      bridge->notifyPluginUnloading(901u, ctx.pluginId);
      QApplication::processEvents();
      QCOMPARE(diagPanel->errorCount(), 0);
    }

    if (auto* caliWidget = const_cast<gridlock::ui::CaliperReportWidget*>(mw.caliperReportWidget());
        caliWidget && caliWidget->profilerView()) {
      gridlock_profile_span_t sp{};
      sp.struct_size = static_cast<uint32_t>(sizeof(sp));
      sp.depth = 0;
      sp.rank = -1;
      sp.path_utf8 = "main/step";
      sp.inclusive_ms = 42.5;
      sp.exclusive_ms = 42.5;
      sp.call_count = 3u;

      gridlock_profile_dataset_desc_t ds{};
      ds.struct_size = static_cast<uint32_t>(sizeof(ds));
      ds.provider_id_utf8 = "papi";
      ds.label_utf8 = "PAPI Run 1";
      ds.spans = &sp;
      ds.span_count = 1u;
      QCOMPARE(api.ui->publish_profile_dataset(api.host_ctx, &ds), GRIDLOCK_OK);
      QApplication::processEvents();
      QCOMPARE(caliWidget->profilerView()->loadedRuns().size(), 1);
      QCOMPARE(caliWidget->profilerView()->loadedRuns().first().label, QStringLiteral("PAPI Run 1"));

      ds.append_comparison = 1;
      ds.label_utf8 = "PAPI Run 2";
      QCOMPARE(api.ui->publish_profile_dataset(api.host_ctx, &ds), GRIDLOCK_OK);
      QApplication::processEvents();
      QCOMPARE(caliWidget->profilerView()->loadedRuns().size(), 2);
    }
  }

  void testLuaMenuSeparatorsOrderingDedupAndUnload() {
    QTemporaryDir isoCfgDir;
    QVERIFY(isoCfgDir.isValid());
    const bool hadCfgEnv = qEnvironmentVariableIsSet("GRIDLOCK_CONFIG_DIR");
    const QByteArray prevCfgEnv = qgetenv("GRIDLOCK_CONFIG_DIR");
    qputenv("GRIDLOCK_CONFIG_DIR", isoCfgDir.path().toUtf8());
    qputenv("GRIDLOCK_TEST_CONFIG_DIR", isoCfgDir.path().toUtf8());
    gridlock::core::ConfigManager::setConfigDirectoryOverride(isoCfgDir.path());
    auto restore = qScopeGuard([&]() {
      gridlock::core::ConfigManager::setConfigDirectoryOverride(QString());
      if (hadCfgEnv) qputenv("GRIDLOCK_CONFIG_DIR", prevCfgEnv);
      else qunsetenv("GRIDLOCK_CONFIG_DIR");
    });

    gridlock::ui::MainWindow mw;
    mw.show();
    QApplication::processEvents();
    auto* pm = mw.pluginManager();
    QVERIFY(pm != nullptr && pm->hostBridge() != nullptr);

    QMenu* vcsMenu = nullptr;
    for (QAction* topAct : mw.menuBar()->actions()) {
      if (topAct && topAct->menu() && topAct->menu()->objectName() == QLatin1String("vcsMenu")) {
        vcsMenu = topAct->menu();
        break;
      }
    }
    QVERIFY(vcsMenu != nullptr);
    const int baseVcsActionCount = vcsMenu->actions().size();

    gridlock::core::plugins::PluginPlaygroundRunner runner(pm);
    const QString luaScript = QStringLiteral(
        "gl.ui.add_menu_separator('VCS')\n"
        "gl.ui.add_menu_item('VCS', 'Item A', function() end)\n"
        "gl.ui.add_menu_separator('VCS')\n"
        "gl.ui.add_menu_item({ menu = 'VCS', separator = true })\n"
        "gl.ui.add_menu_item({ menu = 'VCS', type = 'separator' })\n"
        "gl.ui.add_menu_item('VCS', 'Item B', function() end)\n"
        "gl.ui.add_menu_separator('VCS')\n");
    QVERIFY2(runner.reloadBuffer(luaScript, QStringLiteral("playground://menu_sep_test.lua")),
             "Lua playground script registering menu items and separators must load cleanly");
    QApplication::processEvents();

    const QList<QAction*> afterLoad = vcsMenu->actions();
    // Expect exact appended slice: [boundarySep, Item A, separator, Item B] (4 actions total).
    QCOMPARE(afterLoad.size(), baseVcsActionCount + 4);
    QVERIFY(afterLoad[baseVcsActionCount]->isSeparator());
    QCOMPARE(afterLoad[baseVcsActionCount + 1]->text(), QStringLiteral("Item A"));
    QVERIFY(afterLoad[baseVcsActionCount + 2]->isSeparator());
    QCOMPARE(afterLoad[baseVcsActionCount + 3]->text(), QStringLiteral("Item B"));

    // Assert zero consecutive stacked separators anywhere in vcsMenu and no trailing separator.
    for (int i = 1; i < afterLoad.size(); ++i) {
      QVERIFY2(!(afterLoad[i - 1]->isSeparator() && afterLoad[i]->isSeparator()),
               "Consecutive separators must collapse cleanly");
    }
    QVERIFY(!afterLoad.last()->isSeparator());

    // Unloading the plugin removes all injected items and separator bars cleanly without manual clearing.
    runner.unloadActive();
    QApplication::processEvents();
    QCOMPARE(vcsMenu->actions().size(), baseVcsActionCount);
  }
};

QTEST_MAIN(TestPluginPlaygroundUi)
#include "test_ui_plugin_playground.moc"
