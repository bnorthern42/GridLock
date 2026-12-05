/**
 * @file test_ui_plugins.cpp
 * @brief Live UI integration tests for GridLock v2.0 C99 plugins: virtual buffers (`gridlock://...`),
 *        extmarks, Emacs/Vim chorded keymap tries, CommandPaletteDialog commands, vetoable `BufWritePre`
 *        autocmds, Preferences -> Plugins lifecycle, and ABI/exception firewall isolation.
 */

#include "test_ui.hpp"

#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest/QtTest>

#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/core/plugins/PluginHostBridge.hpp"
#include "../../src/core/plugins/PluginInstaller.hpp"
#include "../../src/core/plugins/loader/PluginManager.hpp"
#include "../../src/core/plugins/loader/PluginManifestParser.hpp"
#include "../../src/ui/EditorTabManager.hpp"
#include "../../src/ui/dialogs/preferences/PluginSettingsPage.hpp"
#include "../../src/ui/dialogs/preferences/PreferencesDialog.hpp"
#include "../../src/ui/dialogs/search/CommandPaletteDialog.hpp"
#include "../../src/ui/docks/BuildDiagnosticsDockWidget.hpp"
#include "../../src/ui/docks/VariablesDockWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"

void gridlockVerifyPluginSubsystemUi(gridlock::ui::MainWindow& mw) {
  QTemporaryDir plugCfgDir;
  QTemporaryDir plugWsDir;
  QVERIFY(plugCfgDir.isValid() && plugWsDir.isValid());

  const bool hadEnv = qEnvironmentVariableIsSet("GRIDLOCK_TEST_CONFIG_DIR");
  const QByteArray prevEnv = qgetenv("GRIDLOCK_TEST_CONFIG_DIR");
  const QString prevWs = gridlock::core::ConfigManager::instance().workspacePath();
  qputenv("GRIDLOCK_TEST_CONFIG_DIR", plugCfgDir.path().toUtf8());

  struct PluginUiScopeCleanup {
    gridlock::ui::MainWindow& win;
    bool restoreEnv;
    QByteArray savedEnv;
    QString savedWs;
    ~PluginUiScopeCleanup() {
      win.setCoordinator(nullptr);
      if (win.pluginManager()) win.pluginManager()->unloadAll();
      if (restoreEnv) qputenv("GRIDLOCK_TEST_CONFIG_DIR", savedEnv);
      else qunsetenv("GRIDLOCK_TEST_CONFIG_DIR");
      gridlock::core::ConfigManager::instance().loadConfig();
      gridlock::core::ConfigManager::instance().setWorkspace(savedWs);
    }
  } scopeCleanup{mw, hadEnv, prevEnv, prevWs};

  auto& cfg = gridlock::core::ConfigManager::instance();
  cfg.loadConfig();
  cfg.setWorkspace(plugWsDir.path());
  cfg.setDisabledPluginIds({});
  cfg.setWorkspaceDisabledPluginIds({});

  const QString globalPlugDir = plugCfgDir.path() + QStringLiteral("/plugins");
  const QString wsPlugDir = plugWsDir.path() + QStringLiteral("/.gridlock/plugins");
  QVERIFY(QDir().mkpath(globalPlugDir) && QDir().mkpath(wsPlugDir));
  QVERIFY(QFile::copy(QStringLiteral(GRIDLOCK_TEST_DUMMY_PLUGIN_SO),
                      QDir(globalPlugDir).filePath(QStringLiteral("01_dummy_v2.so"))));
  QVERIFY(QFile::copy(QStringLiteral(GRIDLOCK_TEST_BAD_ABI_PLUGIN_SO),
                      QDir(globalPlugDir).filePath(QStringLiteral("02_bad_v1.so"))));

  const QString wsUntrustedPath = QDir(wsPlugDir).filePath(QStringLiteral("03_ws_probe.so"));
  QVERIFY(QFile::copy(QStringLiteral(GRIDLOCK_TEST_DUMMY_PLUGIN_SO), wsUntrustedPath));
  {
    QFile wf(wsUntrustedPath);
    QVERIFY(wf.open(QIODevice::Append));
    QCOMPARE(wf.write("\0", 1), qint64{1});
  }

  QVERIFY(mw.pluginManager() != nullptr);
  auto* bridge = mw.pluginManager()->hostBridge();
  QStringList pluginLogs;
  QObject::connect(bridge, &gridlock::core::plugins::PluginHostBridge::pluginLogReceived, &mw,
                   [&](const QString&, int, const QString& msg) { pluginLogs.append(msg); });

  QCOMPARE(mw.pluginManager()->discoverAndLoad(), 1);
  QApplication::processEvents();
  mw.rebuildToolsPluginsMenu();

  // 1. Virtual buffer `gridlock://mpi-status` materialized in EditorTabManager with extmarks rendered.
  auto* tabMgr = mw.editorTabManager();
  QVERIFY(tabMgr != nullptr);
  const uint64_t vbufId = bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://mpi-status"));
  QVERIFY(vbufId != GRIDLOCK_INVALID_BUF_ID);
  gridlock::ui::SourceCodeView* vbufView = tabMgr->viewForBufferId(vbufId);
  QVERIFY2(vbufView != nullptr, "Virtual buffer gridlock://mpi-status must open in EditorTabManager");
  QVERIFY(vbufView->isReadOnly());
  QVERIFY(vbufView->toPlainText().contains(QStringLiteral("Rank 0 -> Rank 1: 0 pending Isend")));
  const auto exts = vbufView->extmarksInLineRange(1, 3);
  QCOMPARE(exts.size(), 1);
  QCOMPARE(exts.first().signText, QStringLiteral("R0"));
  QCOMPARE(exts.first().virtText, QStringLiteral("[0.12 ms latency]"));
  QVERIFY(!vbufView->grab().isNull());

  // 2. CommandPaletteDialog surfaces registered v2.0 command `mpi.inspect_ring` with keymap shortcut hint.
  {
    gridlock::ui::CommandPaletteDialog palette(&mw);
    palette.populateFromMainWindow(&mw);
    auto* searchEdit = palette.findChild<QLineEdit*>();
    auto* resultsList = palette.findChild<QListWidget*>();
    QVERIFY(searchEdit != nullptr && resultsList != nullptr);
    searchEdit->setText(QStringLiteral("mpi.inspect_ring"));
    QApplication::processEvents();
    bool foundCmd = false;
    for (int i = 0; i < resultsList->count(); ++i) {
      if (resultsList->item(i)->text().contains(QStringLiteral("mpi.inspect_ring"))) {
        foundCmd = true;
        break;
      }
    }
    QVERIFY2(foundCmd, "CommandPaletteDialog must surface registered v2.0 plugin command mpi.inspect_ring");
  }
  QVERIFY(mw.findChild<QAction*>(QStringLiteral("pluginCmd_mpi.inspect_ring")) != nullptr);

  // 3. Live SourceCodeView keyPressEvent: Emacs `C-c m r` in Insert mode & Vim `<leader>mr` in Normal mode,
  //    plus vetoable `BufWritePre` cancelling `saveToFile()` on `*veto_me*`!
  const QString vetoPath = plugWsDir.filePath(QStringLiteral("veto_me.cpp"));
  const QString allowPath = plugWsDir.filePath(QStringLiteral("allowed.cpp"));
  {
    QFile vf(vetoPath);
    QVERIFY(vf.open(QIODevice::WriteOnly | QIODevice::Text));
    vf.write("int original = 1;\n");
  }
  {
    QFile af(allowPath);
    QVERIFY(af.open(QIODevice::WriteOnly | QIODevice::Text));
    af.write("int ok = 1;\n");
  }

  gridlock::ui::SourceCodeView* vetoView = tabMgr->openFile(vetoPath);
  QVERIFY(vetoView != nullptr);
  QCOMPARE(vetoView->editorMode(), static_cast<int32_t>(GRIDLOCK_KEYMAP_MODE_INSERT));
  const QString beforeKeys = vetoView->toPlainText();

  // Send Emacs multi-key chord C-c m r: partial prefix must NOT insert 'm' or 'r' into buffer!
  QTest::keyClick(vetoView, Qt::Key_C, Qt::ControlModifier);
  QTest::keyClick(vetoView, Qt::Key_M);
  QCOMPARE(vetoView->toPlainText(), beforeKeys);
  QTest::keyClick(vetoView, Qt::Key_R);
  QCOMPARE(vetoView->toPlainText(), beforeKeys);
  QVERIFY(pluginLogs.contains(QStringLiteral("cmd:mpi.inspect_ring:calls=1:args=emacs")));

  // Switch to Normal mode -> ModeChanged autocmd fires -> send Vim `<leader>mr` (`<Space> m r`) -> press `i` for Insert.
  vetoView->setEditorMode(GRIDLOCK_KEYMAP_MODE_NORMAL);
  QVERIFY(pluginLogs.contains(QStringLiteral("autocmd:mode_changed:2->1")));
  QTest::keyClick(vetoView, Qt::Key_Space);
  QTest::keyClick(vetoView, Qt::Key_M);
  QTest::keyClick(vetoView, Qt::Key_R);
  QCOMPARE(vetoView->toPlainText(), beforeKeys);
  QVERIFY(pluginLogs.contains(QStringLiteral("cmd:mpi.inspect_ring:calls=2:args=vim")));
  QTest::keyClick(vetoView, Qt::Key_I);
  QCOMPARE(vetoView->editorMode(), static_cast<int32_t>(GRIDLOCK_KEYMAP_MODE_INSERT));

  // Modify veto_me.cpp and attempt saveToFile() -> priority-10 BufWritePre vetoes save before disk write!
  vetoView->setPlainText(QStringLiteral("int mutated = 99;\n"));
  QVERIFY2(!vetoView->saveToFile(), "BufWritePre *veto = true must cancel SourceCodeView::saveToFile()");
  QVERIFY(pluginLogs.contains(QStringLiteral("autocmd:prio50:veto=1")));
  {
    QFile checkDisk(vetoPath);
    QVERIFY(checkDisk.open(QIODevice::ReadOnly | QIODevice::Text));
    QCOMPARE(QString::fromUtf8(checkDisk.readAll()), QStringLiteral("int original = 1;\n"));
  }

  // Non-vetoed file saves cleanly to disk.
  gridlock::ui::SourceCodeView* allowView = tabMgr->openFile(allowPath);
  QVERIFY(allowView != nullptr);
  allowView->setPlainText(QStringLiteral("int ok = 42;\n"));
  QVERIFY(allowView->saveToFile());

  // 4. Custom Type Visualizer (VariablesDockWidget), Rank 2 Custom Badge (ServerRackView),
  //    and Vetoable DebugLaunchPre / RankStopped Autocmds from compiled C99 .so plugin.
  auto* varsDock = mw.findChild<gridlock::VariablesDockWidget*>();
  QVERIFY(varsDock != nullptr && varsDock->variableModel() != nullptr);
  varsDock->setFocusedRank(0, 4);
  QJsonArray locals;
  locals.append(QJsonObject{
      {QStringLiteral("name"), QStringLiteral("A")},
      {QStringLiteral("type"), QStringLiteral("mfem::SparseMatrix")},
      {QStringLiteral("value"), QStringLiteral("{raw_ptr = 0x1000}")},
  });
  QVERIFY(varsDock->applyLocalsForRank(0, locals));
  auto* varModel = varsDock->variableModel();
  QCOMPARE(varModel->rowCount(), 1);
  const QModelIndex matNameIdx = varModel->index(0, 0);
  const QModelIndex matValIdx = varModel->index(0, 1);
  QCOMPARE(varModel->data(matValIdx, Qt::DisplayRole).toString(), QStringLiteral("nnz=42, rows=6"));
  QCOMPARE(varModel->rowCount(matNameIdx), 2);
  QCOMPARE(varModel->data(varModel->index(0, 0, matNameIdx), Qt::DisplayRole).toString(), QStringLiteral("nnz"));
  QCOMPARE(varModel->data(varModel->index(0, 1, matNameIdx), Qt::DisplayRole).toString(), QStringLiteral("42"));
  QCOMPARE(varModel->data(varModel->index(1, 0, matNameIdx), Qt::DisplayRole).toString(), QStringLiteral("rows"));
  QCOMPARE(varModel->data(varModel->index(1, 1, matNameIdx), Qt::DisplayRole).toString(), QStringLiteral("6"));

  auto* rack = mw.serverRackView();
  QVERIFY(rack != nullptr);
  rack->resetRanks(4);
  QCOMPARE(rack->effectiveBadgeTextForRank(2), QStringLiteral("SKEW"));
  QCOMPARE(rack->effectiveBadgeColorForRank(2), QColor(gridlock::core::ThemeManager::activePalette().warningHex));
  QVERIFY(!rack->grab().isNull());

  // Vetoable DebugLaunchPre cancels launch for "*veto_launch*", and RankStopped delivers rank on GUI thread.
  QVERIFY(mw.checkPluginDebugLaunchVeto(QStringLiteral("/tmp/veto_launch_solver"), 4));
  QVERIFY(pluginLogs.contains(QStringLiteral("autocmd:debug_launch_pre:veto=1")));
  QVERIFY(!mw.checkPluginDebugLaunchVeto(QStringLiteral("/tmp/clean_solver"), 4));
  mw.notifyRankStopped(2, QStringLiteral("solver.cpp"), 55, QStringLiteral("breakpoint-hit"));
  QApplication::processEvents();
  QVERIFY(pluginLogs.contains(QStringLiteral("autocmd:rank_stopped:rank=2:reason=breakpoint-hit")));

  // 5. Declarative UI Surfaces (Milestone 2B): table panel in #BottomConsoleTabs,
  //    status-bar segment ("mpi.audit" -> "2 collectives"), and anchored floating popup.
  auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"));
  QVERIFY(bottomTabs != nullptr);
  auto* auditTable = mw.findChild<QTableView*>(QStringLiteral("pluginPanelWidget_mpi.collective_audit"));
  QVERIFY2(auditTable != nullptr, "Declarative table panel 'MPI Collective Audit' must mount in BottomConsoleTabs");
  QVERIFY(auditTable->model() != nullptr);
  QCOMPARE(auditTable->model()->rowCount(), 2);
  QCOMPARE(auditTable->model()->columnCount(), 3);
  QCOMPARE(auditTable->model()->data(auditTable->model()->index(0, 1)).toString(), QStringLiteral("MPI_Allreduce"));
  QCOMPARE(auditTable->model()->data(auditTable->model()->index(1, 2)).toString(), QStringLiteral("STALLED"));
  bool foundAuditTab = false;
  for (int i = 0; i < bottomTabs->count(); ++i) {
    if (bottomTabs->tabText(i) == QStringLiteral("MPI Collective Audit")) {
      foundAuditTab = true;
      break;
    }
  }
  QVERIFY(foundAuditTab);

  auto* statusSegBtn = mw.findChild<QToolButton*>(QStringLiteral("pluginStatusSegment_mpi.audit"));
  QVERIFY2(statusSegBtn != nullptr, "Declarative status-bar segment 'mpi.audit' must mount in statusBar()");
  QCOMPARE(statusSegBtn->text(), QStringLiteral("2 collectives"));

  QVERIFY(!bridge->uiRegistry()->popupIds().isEmpty());
  const uint64_t popId = bridge->uiRegistry()->popupIds().first();
  auto* popupFrame = mw.findChild<QFrame*>(QStringLiteral("pluginFloatingPopup_%1").arg(popId));
  QVERIFY2(popupFrame != nullptr && popupFrame->isVisible(), "Anchored floating popup must render over buffer");
  auto* popupBody = popupFrame->findChild<QLabel*>(QStringLiteral("pluginPopupBody_%1").arg(popId));
  QVERIFY(popupBody != nullptr && popupBody->text().contains(QStringLiteral("0.12 ms RTT across ring")));
  QVERIFY(!popupFrame->grab().isNull());

  // 5b. Retained-mode 2D Canvas panel (`mpi.field_canvas`): renders non-empty, dispatches C99 click handler
  //     with resolved 4x4 grid cell coordinates, and supports `GRIDLOCK_PANEL_DOCK_POPUP` floating tool overlay.
  auto* canvasWidget = mw.findChild<QWidget*>(QStringLiteral("pluginPanelWidget_mpi.field_canvas"));
  QVERIFY2(canvasWidget != nullptr, "GRIDLOCK_PANEL_CANVAS 'mpi.field_canvas' must mount in BottomConsoleTabs");
  bottomTabs->setCurrentWidget(canvasWidget);
  canvasWidget->resize(240, 200);
  QApplication::processEvents();
  const QPixmap canvasSnap = canvasWidget->grab();
  QVERIFY(!canvasSnap.isNull() && canvasSnap.width() >= 200 && canvasSnap.height() >= 160);
  QTest::mouseClick(canvasWidget, Qt::LeftButton, Qt::NoModifier, canvasWidget->rect().center());
  QApplication::processEvents();
  bool sawCanvasClick = false;
  for (const QString& l : pluginLogs) {
    if (l.startsWith(QStringLiteral("canvas:click:row=")) && l.contains(QStringLiteral(":btn=1")) &&
        !l.contains(QStringLiteral("row=-1")) && !l.contains(QStringLiteral("col=-1"))) {
      sawCanvasClick = true;
      break;
    }
  }
  QVERIFY2(sawCanvasClick, "Clicking PluginCanvasWidget must invoke C99 click handler with resolved (row, col)");

  // Popup/floating canvas overlay opens in a Qt::Tool dialog rather than docking into BottomConsoleTabs.
  {
    gridlock::core::plugins::PluginBindingContext pctx;
    pctx.bridge = bridge; pctx.numericPluginId = 909u; pctx.pluginId = QStringLiteral("org.test.popup_canvas");
    const gridlock_host_api_t papi = bridge->makeHostApi(&pctx);
    pctx.boundApi = &papi;
    gridlock_panel_desc_t pdesc{};
    pdesc.struct_size = static_cast<uint32_t>(sizeof(pdesc));
    pdesc.panel_key_utf8 = "stack.memory.inspector";
    pdesc.title_utf8 = "Stack Memory Inspector";
    pdesc.kind = GRIDLOCK_PANEL_CANVAS;
    pdesc.dock_area = GRIDLOCK_PANEL_DOCK_POPUP;
    gridlock_panel_id_t fpid = GRIDLOCK_INVALID_PANEL_ID;
    QCOMPARE(papi.ui->create_panel(papi.host_ctx, &pdesc, &fpid), GRIDLOCK_OK);
    QApplication::processEvents();
    auto* floatDlg = mw.findChild<QWidget*>(QStringLiteral("pluginFloatingPanel_stack.memory.inspector"));
    QVERIFY2(floatDlg != nullptr && (floatDlg->windowFlags() & Qt::Tool),
             "GRIDLOCK_PANEL_DOCK_POPUP must wrap PluginCanvasWidget in a floating Qt::Tool overlay");
    auto* floatCanvas = floatDlg->findChild<QWidget*>(QStringLiteral("pluginPanelWidget_stack.memory.inspector"));
    QVERIFY(floatCanvas != nullptr && bottomTabs->indexOf(floatCanvas) < 0);
    bridge->notifyPluginUnloading(pctx.numericPluginId, pctx.pluginId);
    QApplication::processEvents();
    QVERIFY(mw.findChild<QWidget*>(QStringLiteral("pluginFloatingPanel_stack.memory.inspector")) == nullptr);
  }

  // 6. Marks, Registers & Custom Plugin Diagnostics (Milestone 2C):
  //    Register 'a' populated by C99 .so; opening 14-line lint_target.cpp triggers mark 'M' at line 12
  //    and diagnostic warning on line 8 painted in SourceCodeView + surfaced in BuildDiagnosticsDockWidget.
  QVERIFY(pluginLogs.contains(QStringLiteral("extras:reg_a=MPI_Allreduce(send, recv, n, MPI_DOUBLE, MPI_SUM, comm);")));
  const QString lintPath = plugWsDir.filePath(QStringLiteral("lint_target.cpp"));
  {
    QFile lf(lintPath);
    QVERIFY(lf.open(QIODevice::WriteOnly | QIODevice::Text));
    for (int i = 1; i <= 14; ++i) {
      lf.write(QStringLiteral("int mpi_step_%1 = %1; // line %1\n").arg(i).toUtf8());
    }
  }
  gridlock::ui::SourceCodeView* lintView = tabMgr->openFile(lintPath);
  QVERIFY(lintView != nullptr);
  QApplication::processEvents();

  QVERIFY(pluginLogs.contains(QStringLiteral("extras:mark_M:line=12:col=4")));
  const auto markOpt = bridge->marksRegsStore()->mark('M');
  QVERIFY(markOpt.has_value());
  QCOMPARE(markOpt->bufferId, lintView->bufferId());
  QCOMPARE(markOpt->line, 12u);
  QCOMPARE(markOpt->col, 4u);
  const auto regAOpt = bridge->marksRegsStore()->registerValue('a');
  QVERIFY(regAOpt.has_value());
  QCOMPARE(*regAOpt, QStringLiteral("MPI_Allreduce(send, recv, n, MPI_DOUBLE, MPI_SUM, comm);"));

  const auto line8Diags = lintView->pluginDiagnosticsForLine(8);
  QCOMPARE(line8Diags.size(), 1);
  QCOMPARE(line8Diags.first().code, QStringLiteral("MPI001"));
  QCOMPARE(line8Diags.first().message, QStringLiteral("Unmatched MPI_Isend without MPI_Wait"));
  bool foundWaveOnLine8 = false;
  for (const auto& sel : lintView->extraSelections()) {
    if (sel.format.underlineStyle() == QTextCharFormat::WaveUnderline &&
        sel.cursor.blockNumber() == 7 &&
        sel.format.toolTip().contains(QStringLiteral("Unmatched MPI_Isend"))) {
      foundWaveOnLine8 = true;
      break;
    }
  }
  QVERIFY2(foundWaveOnLine8, "SourceCodeView must render WaveUnderline selection for plugin diagnostic on line 8");
  QVERIFY(!lintView->grab().isNull());

  auto* buildDock = mw.findChild<gridlock::ui::BuildDiagnosticsDockWidget*>();
  QVERIFY(buildDock != nullptr);
  bool foundInBuildDock = false;
  for (const auto& d : buildDock->diagnostics()) {
    if (d.line == 8 && d.message.contains(QStringLiteral("Unmatched MPI_Isend"))) {
      foundInBuildDock = true;
      break;
    }
  }
  QVERIFY2(foundInBuildDock, "BuildDiagnosticsDockWidget must surface custom plugin diagnostic");

  // 7. Preferences -> Plugins page reflects v2.0 plugin, rejected v1.0 plugin, and untrusted workspace binary;
  //    disabling the v2.0 plugin purges virtual buffers, commands, keymaps, autocmds, visualizers, rank badges,
  //    declarative panels, status segments, floating popups, marks, registers, and plugin diagnostics cleanly.
  {
    gridlock::ui::PreferencesDialog pd(&mw);
    auto* page = pd.findChild<gridlock::ui::PluginSettingsPage*>();
    QVERIFY(page != nullptr && page->pluginTable() != nullptr);
    QCOMPARE(page->pluginTable()->rowCount(), 3);
  }
  QVERIFY(mw.pluginManager()->setPluginEnabled(QStringLiteral("org.gridlock.test.dummy_v2"), false));
  QApplication::processEvents();
  QCOMPARE(bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://mpi-status")), GRIDLOCK_INVALID_BUF_ID);
  QVERIFY(tabMgr->viewForBufferId(vbufId) == nullptr);
  QVERIFY(bridge->commandRegistry()->commands().isEmpty());
  QVERIFY(vetoView->saveToFile());
  QCOMPARE(varModel->data(varModel->index(0, 1), Qt::DisplayRole).toString(), QStringLiteral("{raw_ptr = 0x1000}"));
  QCOMPARE(varModel->rowCount(varModel->index(0, 0)), 0);
  QCOMPARE(rack->effectiveBadgeTextForRank(2), QStringLiteral("IDLE"));
  QVERIFY(mw.findChild<QTableView*>(QStringLiteral("pluginPanelWidget_mpi.collective_audit")) == nullptr);
  QVERIFY(mw.findChild<QWidget*>(QStringLiteral("pluginPanelWidget_mpi.field_canvas")) == nullptr);
  QVERIFY(mw.findChild<QToolButton*>(QStringLiteral("pluginStatusSegment_mpi.audit")) == nullptr);
  QVERIFY(mw.findChild<QFrame*>(QStringLiteral("pluginFloatingPopup_%1").arg(popId)) == nullptr);
  QVERIFY(!bridge->marksRegsStore()->mark('M').has_value());
  QVERIFY(!bridge->marksRegsStore()->registerValue('a').has_value());
  QVERIFY(lintView->pluginDiagnosticsForLine(8).isEmpty());
  bool residualPluginDiag = false;
  for (const auto& d : buildDock->diagnostics()) {
    if (d.message.contains(QStringLiteral("Unmatched MPI_Isend"))) {
      residualPluginDiag = true;
      break;
    }
  }
  QVERIFY(!residualPluginDiag);

  // 8. Reference C99 `sparse_matrix_viz` plugin: custom SparseMatrix visualizer & `viz.matrix_summary` virtual buffer.
#ifdef GRIDLOCK_EXAMPLE_SPARSE_MATRIX_SO
  QVERIFY2(mw.pluginManager()->loadPluginFromPath(QStringLiteral(GRIDLOCK_EXAMPLE_SPARSE_MATRIX_SO)),
           "Reference C99 sparse_matrix_viz plugin must load cleanly");
  QApplication::processEvents();
  QJsonArray sparseLocals;
  sparseLocals.append(QJsonObject{
      {QStringLiteral("name"), QStringLiteral("K")},
      {QStringLiteral("type"), QStringLiteral("mfem::SparseMatrix")},
      {QStringLiteral("value"), QStringLiteral("{rows = 100, cols = 100, nnz = 480}")},
  });
  QVERIFY(varsDock->applyLocalsForRank(0, sparseLocals));
  QCOMPARE(varModel->rowCount(), 1);
  const QModelIndex kNameIdx = varModel->index(0, 0);
  const QModelIndex kValIdx = varModel->index(0, 1);
  QCOMPARE(varModel->data(kValIdx, Qt::DisplayRole).toString(), QStringLiteral("100 x 100, nnz=480"));
  QCOMPARE(varModel->rowCount(kNameIdx), 4);
  QCOMPARE(varModel->data(varModel->index(0, 0, kNameIdx), Qt::DisplayRole).toString(), QStringLiteral("rows"));
  QCOMPARE(varModel->data(varModel->index(0, 1, kNameIdx), Qt::DisplayRole).toString(), QStringLiteral("100"));
  QCOMPARE(varModel->data(varModel->index(1, 0, kNameIdx), Qt::DisplayRole).toString(), QStringLiteral("cols"));
  QCOMPARE(varModel->data(varModel->index(2, 0, kNameIdx), Qt::DisplayRole).toString(), QStringLiteral("nnz"));
  QCOMPARE(varModel->data(varModel->index(2, 1, kNameIdx), Qt::DisplayRole).toString(), QStringLiteral("480"));
  QCOMPARE(varModel->data(varModel->index(3, 0, kNameIdx), Qt::DisplayRole).toString(), QStringLiteral("density"));
  QCOMPARE(varModel->data(varModel->index(3, 1, kNameIdx), Qt::DisplayRole).toString(), QStringLiteral("4.80%"));

  QCOMPARE(bridge->commandRegistry()->invokeCommand(QStringLiteral("viz.matrix_summary")), GRIDLOCK_OK);
  QApplication::processEvents();
  const uint64_t matBufId = bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://matrix-summary"));
  QVERIFY2(matBufId != GRIDLOCK_INVALID_BUF_ID, "viz.matrix_summary must open gridlock://matrix-summary");
  gridlock::ui::SourceCodeView* matView = tabMgr->viewForBufferId(matBufId);
  QVERIFY(matView != nullptr && matView->toPlainText().contains(QStringLiteral("100 x 100")));

  mw.pluginManager()->unloadAll();
  QApplication::processEvents();
  QCOMPARE(bridge->bufferStore()->findBuffer(QStringLiteral("gridlock://matrix-summary")), GRIDLOCK_INVALID_BUF_ID);
#endif
}

void TestMainWindowUI::testPluginAbiFirewallReclaimAndMiTraceExport() {
#ifdef __linux__
  QTemporaryDir sandbox;
  QVERIFY(sandbox.isValid());
  auto compilePlug = [&](const QString& stem, const QByteArray& cppBody) -> QString {
    const QString src = sandbox.filePath(stem + QStringLiteral(".cpp"));
    const QString so = sandbox.filePath(QStringLiteral("lib") + stem + QStringLiteral(".so"));
    QFile f(src);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text) || f.write(cppBody) < 0) return {};
    f.close();
    QProcess gpp;
    gpp.start(QStringLiteral("g++"), {QStringLiteral("-std=c++23"), QStringLiteral("-O0"), QStringLiteral("-shared"), QStringLiteral("-fPIC"),
                                      QStringLiteral("-I") + QStringLiteral(GRIDLOCK_TEST_INCLUDE_DIR),
                                      src, QStringLiteral("-o"), so});
    return (gpp.waitForFinished(10000) && gpp.exitCode() == 0) ? so : QString();
  };

  gridlock::core::plugins::PluginManager pm;

  // 1. Oversized struct_size rejected cleanly.
  const QString bigSo = compilePlug(QStringLiteral("oversized_desc"),
      "#include \"gridlock/plugin_api.h\"\n"
      "extern \"C\" GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL "
      "gridlock_plugin_init(const gridlock_host_api_t*, gridlock_plugin_descriptor_t* d) {\n"
      "  d->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
      "  d->struct_size = sizeof(gridlock_plugin_descriptor_t) + 512u;\n"
      "  d->plugin_id_utf8 = \"org.test.big\"; d->plugin_name_utf8 = \"Big\"; return GRIDLOCK_OK;\n}\n");
  QVERIFY(!bigSo.isEmpty());
  QVERIFY(!pm.loadPluginFromPath(bigSo));
  QVERIFY(pm.plugins().last().errorMessage.contains(QStringLiteral("struct_size")));

  // 2. Non-zero reserved_flags rejected cleanly.
  const QString flagsSo = compilePlug(QStringLiteral("bad_flags"),
      "#include \"gridlock/plugin_api.h\"\n"
      "extern \"C\" GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL "
      "gridlock_plugin_init(const gridlock_host_api_t*, gridlock_plugin_descriptor_t* d) {\n"
      "  d->api_version = GRIDLOCK_PLUGIN_API_VERSION;\n"
      "  d->struct_size = sizeof(gridlock_plugin_descriptor_t);\n"
      "  d->reserved_flags = 1u; d->plugin_id_utf8 = \"org.test.flags\"; d->plugin_name_utf8 = \"Flags\"; return GRIDLOCK_OK;\n}\n");
  QVERIFY(!flagsSo.isEmpty());
  QVERIFY(!pm.loadPluginFromPath(flagsSo));
  QVERIFY(pm.plugins().last().errorMessage.contains(QStringLiteral("reserved_flags")));

  // 3. Throwing init + leaked alloc_bytes: caught by firewall and leaked block auto-reclaimed.
  const QString throwInitSo = compilePlug(QStringLiteral("throw_init"),
      "#include \"gridlock/plugin_api.h\"\n#include <stdexcept>\n"
      "extern \"C\" GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL "
      "gridlock_plugin_init(const gridlock_host_api_t* h, gridlock_plugin_descriptor_t*) {\n"
      "  (void)h->core->alloc_bytes(h->host_ctx, 128u);\n"
      "  throw std::runtime_error(\"boom_in_init\");\n}\n");
  QVERIFY(!throwInitSo.isEmpty());
  QVERIFY(!pm.loadPluginFromPath(throwInitSo));
  QVERIFY(pm.plugins().last().errorMessage.contains(QStringLiteral("boom_in_init")));
  QCOMPARE(pm.hostBridge()->liveAllocationCount(), 0);

  // 4. Throwing lifecycle callbacks + leaked alloc_bytes reclaimed automatically on unloadAll().
  const QString throwCbSo = compilePlug(QStringLiteral("throw_callbacks"),
      "#include \"gridlock/plugin_api.h\"\n#include <stdexcept>\n"
      "static GridLockStatus GRIDLOCK_CALL onStart(void*, const gridlock_host_api_t*, int32_t) { throw std::runtime_error(\"start_boom\"); }\n"
      "static GridLockStatus GRIDLOCK_CALL onStop(void*, const gridlock_host_api_t*, const GridLockStopInfo*) { throw std::runtime_error(\"stop_boom\"); }\n"
      "static GridLockStatus GRIDLOCK_CALL onEnd(void*, const gridlock_host_api_t*) { throw std::runtime_error(\"end_boom\"); }\n"
      "static void GRIDLOCK_CALL onShutdown(void*, const gridlock_host_api_t*) { throw std::runtime_error(\"shut_boom\"); }\n"
      "extern \"C\" GRIDLOCK_PLUGIN_EXPORT GridLockStatus GRIDLOCK_CALL "
      "gridlock_plugin_init(const gridlock_host_api_t* h, gridlock_plugin_descriptor_t* d) {\n"
      "  (void)h->core->alloc_bytes(h->host_ctx, 64u);\n"
      "  d->api_version = GRIDLOCK_PLUGIN_API_VERSION; d->struct_size = sizeof(gridlock_plugin_descriptor_t);\n"
      "  d->plugin_id_utf8 = \"org.test.throw_cb\"; d->plugin_name_utf8 = \"ThrowCb\"; d->plugin_version_utf8 = \"2.0.0\";\n"
      "  d->on_session_start = &onStart; d->on_rank_stopped = &onStop; d->on_session_end = &onEnd; d->shutdown = &onShutdown;\n"
      "  return GRIDLOCK_OK;\n}\n");
  QVERIFY(!throwCbSo.isEmpty());
  QVERIFY(pm.loadPluginFromPath(throwCbSo));
  QCOMPARE(pm.hostBridge()->liveAllocationCount(), 1);
  pm.notifySessionStarted(2);
  pm.notifyRankStopped(0, QStringLiteral("/tmp/a.cpp"), 10);
  pm.notifySessionEnded();
  pm.unloadAll();
  QCOMPARE(pm.hostBridge()->liveAllocationCount(), 0);

  // 5. MainWindow Tools -> Export Sanitized GDB/MI Trace action and exportSanitizedMiTrace().
  auto& mw = gridlock::tests::acquireSharedMainWindow();
  auto* exportAct = mw.findChild<QAction*>(QStringLiteral("actionExportSanitizedMiTrace"));
  QVERIFY(exportAct != nullptr);
  gridlock::GdbRankCoordinator coord;
  coord.initializeMockSession(1, false);
  coord.processGdbOutput(0, QStringLiteral("*stopped,reason=\"breakpoint-hit\",frame={addr=\"0x401000\",fullname=\"/home/alice/app.cpp\",line=\"7\"}\n"));
  mw.setCoordinator(&coord);
  const QString traceFile = sandbox.filePath(QStringLiteral("ui_export.mi.log"));
  QVERIFY(mw.exportSanitizedMiTrace(traceFile));
  QFile tf(traceFile);
  QVERIFY(tf.open(QIODevice::ReadOnly | QIODevice::Text));
  const QString text = QString::fromUtf8(tf.readAll());
  QVERIFY(text.contains(QStringLiteral("# GridLock Sanitized GDB/MI Session Trace")));
  QVERIFY(text.contains(QStringLiteral("/home/<USER>/app.cpp")));
  QVERIFY(!text.contains(QStringLiteral("alice")));
  mw.setCoordinator(nullptr);

  // 6. MainWindow Tools -> Clean Stale HPC Shared Memory action and cleanHpcFabricRemnants().
  auto* cleanShmAct = mw.findChild<QAction*>(QStringLiteral("actionCleanHpcShmRemnants"));
  QVERIFY(cleanShmAct != nullptr);
  const QString shmBox = sandbox.filePath(QStringLiteral("shm_ui_test"));
  QVERIFY(QDir().mkpath(shmBox));
  const QString staleShm = shmBox + QStringLiteral("/psm3_shm.9999.0");
  { QFile sf(staleShm); QVERIFY(sf.open(QIODevice::WriteOnly)); sf.write("0123456789"); }
  QCOMPARE(mw.cleanHpcFabricRemnants(shmBox), 1);
  QVERIFY(!QFile::exists(staleShm));
#endif
}

void TestMainWindowUI::testManagePluginsDialogCleanCloseNoUaf() {
  auto& mw = gridlock::tests::acquireSharedMainWindow();
  mw.rebuildToolsPluginsMenu();
  auto* manageAct = mw.findChild<QAction*>(QStringLiteral("actionManagePlugins"));
  QVERIFY(manageAct != nullptr);

  auto exerciseModalPrefs = [&](auto triggerFn, bool expectPluginsTab) {
    bool observed = false;
    bool hadDeleteOnClose = true;
    QString selectedCategory;
    QPointer<gridlock::ui::PreferencesDialog> guard;
    QTimer::singleShot(0, &mw, [&]() {
      auto* dlg = qobject_cast<gridlock::ui::PreferencesDialog*>(QApplication::activeModalWidget());
      if (!dlg) dlg = mw.findChild<gridlock::ui::PreferencesDialog*>();
      if (!dlg) return;
      observed = true;
      guard = dlg;
      hadDeleteOnClose = dlg->testAttribute(Qt::WA_DeleteOnClose);
      if (auto* tree = dlg->categoryTree(); tree && tree->currentItem()) selectedCategory = tree->currentItem()->text(0);
      dlg->close();
      if (dlg->isVisible()) dlg->reject();
    });
    triggerFn();
    QApplication::processEvents();
    QVERIFY(observed && !hadDeleteOnClose);
    if (expectPluginsTab) QCOMPARE(selectedCategory, QStringLiteral("Plugins"));
    QVERIFY(guard.isNull() && mw.findChild<gridlock::ui::PreferencesDialog*>() == nullptr);
  };

  exerciseModalPrefs([&]() { manageAct->trigger(); }, true);
  exerciseModalPrefs([&]() { mw.openPreferences(); }, false);
}

void TestMainWindowUI::testVirtualBufferFocusKeymapConsumptionAndGroupedMenus() {
  auto& mw = gridlock::tests::acquireSharedMainWindow();
  auto* tabMgr = mw.editorTabManager();
  QVERIFY(tabMgr != nullptr && mw.pluginManager() != nullptr);
  auto* bridge = mw.pluginManager()->hostBridge();
  QVERIFY(bridge != nullptr);

  QTemporaryDir sandbox;
  QVERIFY(sandbox.isValid());
  const QString otherFile = sandbox.filePath(QStringLiteral("other.cpp"));
  {
    QFile f(otherFile);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    f.write("int other = 1;\n");
  }
  gridlock::ui::SourceCodeView* otherView = tabMgr->openFile(otherFile);
  QVERIFY(otherView != nullptr);
  QCOMPARE(tabMgr->currentSourceCodeView(), otherView);

  gridlock::core::plugins::PluginBindingContext ctx;
  ctx.bridge = bridge;
  ctx.numericPluginId = 777u;
  ctx.pluginId = QStringLiteral("org.test.gridgame");
  ctx.workspaceTrusted = true;
  const gridlock_host_api_t api = bridge->makeHostApi(&ctx);
  ctx.boundApi = &api;

  auto cleanup = qScopeGuard([&]() {
    bridge->notifyPluginUnloading(ctx.numericPluginId, ctx.pluginId);
    mw.rebuildToolsPluginsMenu();
  });

  // 1. Virtual buffer open_virtual activates/focuses the tab and set_lines immediately updates SourceCodeView.
  gridlock_buf_id_t vbufId = GRIDLOCK_INVALID_BUF_ID;
  QCOMPARE(api.buf->open_virtual(api.host_ctx, "gridlock://test-view", "Test View",
                                 GRIDLOCK_BUF_FLAG_READONLY | GRIDLOCK_BUF_FLAG_SCRATCH, &vbufId),
           GRIDLOCK_OK);
  QVERIFY(vbufId != GRIDLOCK_INVALID_BUF_ID);
  QApplication::processEvents();

  gridlock::ui::SourceCodeView* vbufView = tabMgr->viewForBufferId(vbufId);
  QVERIFY2(vbufView != nullptr, "Virtual buffer gridlock://test-view must open in EditorTabManager");
  QCOMPARE(tabMgr->currentSourceCodeView(), vbufView);

  // Switch away and reopen existing virtual buffer -> must re-activate the existing tab!
  tabMgr->setCurrentWidget(otherView);
  QCOMPARE(tabMgr->currentSourceCodeView(), otherView);
  gridlock_buf_id_t reopenedId = GRIDLOCK_INVALID_BUF_ID;
  QCOMPARE(api.buf->open_virtual(api.host_ctx, "gridlock://test-view", "Test View",
                                 GRIDLOCK_BUF_FLAG_READONLY | GRIDLOCK_BUF_FLAG_SCRATCH, &reopenedId),
           GRIDLOCK_OK);
  QCOMPARE(reopenedId, vbufId);
  QCOMPARE(tabMgr->currentSourceCodeView(), vbufView);

  // Live set_lines updates visible SourceCodeView immediately without spurious textChanged bounce.
  QSignalSpy textChangedSpy(vbufView, &gridlock::ui::SourceCodeView::textChanged);
  const char* initialLines[2] = {"row 1", "row 2"};
  QCOMPARE(api.buf->set_lines(api.host_ctx, vbufId, 0, -1, initialLines, 2u), GRIDLOCK_OK);
  QCOMPARE(vbufView->toPlainText(), QStringLiteral("row 1\nrow 2"));
  QCOMPARE(textChangedSpy.count(), 0);

  // 2. Keymap consumption: ShortcutOverride + keyPressEvent consume <Space> and modal 'h' without leak or tab close.
  struct KeyTestState {
    int spaceCount = 0;
    int leftCount = 0;
    int menuCmdCount = 0;
    QString lastMenuCmd;
  } kstate;

  auto spaceCb = [](void* pctx, const char*, const char*) noexcept -> GridLockStatus {
    static_cast<KeyTestState*>(pctx)->spaceCount++;
    return GRIDLOCK_OK;
  };
  auto leftCb = [](void* pctx, const char*, const char*) noexcept -> GridLockStatus {
    static_cast<KeyTestState*>(pctx)->leftCount++;
    return GRIDLOCK_OK;
  };
  auto menuCb = [](void* pctx, const char* id, const char*) noexcept -> GridLockStatus {
    auto* st = static_cast<KeyTestState*>(pctx);
    st->menuCmdCount++;
    st->lastMenuCmd = QString::fromUtf8(id ? id : "");
    return GRIDLOCK_OK;
  };

  gridlock_command_desc_t cSpace{};
  cSpace.struct_size = sizeof(cSpace);
  cSpace.command_id_utf8 = "lua.keymap_fn_1";
  cSpace.title_utf8 = "<Space>";
  cSpace.callback = spaceCb;
  cSpace.plugin_ctx = &kstate;
  QCOMPARE(api.keymap->register_command(api.host_ctx, &cSpace), GRIDLOCK_OK);

  gridlock_command_desc_t cLeft{};
  cLeft.struct_size = sizeof(cLeft);
  cLeft.command_id_utf8 = "lua.keymap_fn_2";
  cLeft.title_utf8 = "h";
  cLeft.callback = leftCb;
  cLeft.plugin_ctx = &kstate;
  QCOMPARE(api.keymap->register_command(api.host_ctx, &cLeft), GRIDLOCK_OK);

  gridlock_keymap_desc_t kmSpace{};
  kmSpace.struct_size = sizeof(kmSpace);
  kmSpace.mode = GRIDLOCK_KEYMAP_MODE_GLOBAL;
  kmSpace.lhs_utf8 = "<Space>";
  kmSpace.command_id_utf8 = "lua.keymap_fn_1";
  kmSpace.buffer_id = vbufId;
  QCOMPARE(api.keymap->set_keymap(api.host_ctx, &kmSpace), GRIDLOCK_OK);

  gridlock_keymap_desc_t kmLeft{};
  kmLeft.struct_size = sizeof(kmLeft);
  kmLeft.mode = GRIDLOCK_KEYMAP_MODE_NORMAL;
  kmLeft.lhs_utf8 = "h";
  kmLeft.command_id_utf8 = "lua.keymap_fn_2";
  kmLeft.buffer_id = vbufId;
  QCOMPARE(api.keymap->set_keymap(api.host_ctx, &kmLeft), GRIDLOCK_OK);

  QKeyEvent spaceOverride(QEvent::ShortcutOverride, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
  spaceOverride.ignore();
  QCoreApplication::sendEvent(vbufView, &spaceOverride);
  QVERIFY2(spaceOverride.isAccepted(),
           "SourceCodeView::event(ShortcutOverride) must accept buffer-local <Space> keymap");

  QTest::keyClick(vbufView, Qt::Key_Space);
  QCOMPARE(kstate.spaceCount, 1);
  QCOMPARE(tabMgr->viewForBufferId(vbufId), vbufView);
  QCOMPARE(tabMgr->currentSourceCodeView(), vbufView);
  QCOMPARE(vbufView->toPlainText(), QStringLiteral("row 1\nrow 2"));

  vbufView->setEditorMode(GRIDLOCK_KEYMAP_MODE_NORMAL);
  QKeyEvent hOverride(QEvent::ShortcutOverride, Qt::Key_H, Qt::NoModifier, QStringLiteral("h"));
  hOverride.ignore();
  QCoreApplication::sendEvent(vbufView, &hOverride);
  QVERIFY2(hOverride.isAccepted(),
           "SourceCodeView::event(ShortcutOverride) must accept modal normal-mode 'h' keymap");
  QTest::keyClick(vbufView, Qt::Key_H);
  QCOMPARE(kstate.leftCount, 1);
  QCOMPARE(tabMgr->viewForBufferId(vbufId), vbufView);
  QCOMPARE(vbufView->toPlainText(), QStringLiteral("row 1\nrow 2"));
  vbufView->setEditorMode(GRIDLOCK_KEYMAP_MODE_INSERT);

  // 3. Per-plugin submenu grouping in Tools -> Plugins: 12 commands -> 1 submenu, helper commands filtered,
  //    and triggering a submenu action executes the registered callback end-to-end.
  QVector<QByteArray> ids, titles;
  ids.reserve(12);
  titles.reserve(12);
  for (int i = 0; i < 12; ++i) {
    ids.append(QStringLiteral("gridgame.cmd_%1").arg(i).toUtf8());
    titles.append(QStringLiteral("Grid Action %1").arg(i).toUtf8());
    gridlock_command_desc_t cd{};
    cd.struct_size = sizeof(cd);
    cd.command_id_utf8 = ids.last().constData();
    cd.title_utf8 = titles.last().constData();
    cd.callback = menuCb;
    cd.plugin_ctx = &kstate;
    QCOMPARE(api.keymap->register_command(api.host_ctx, &cd), GRIDLOCK_OK);
  }

  mw.rebuildToolsPluginsMenu();
  auto* toolsPluginsMenu = mw.findChild<QMenu*>(QStringLiteral("menuToolsPlugins"));
  QVERIFY(toolsPluginsMenu != nullptr);

  int pluginSubmenus = 0;
  int flatPluginActions = 0;
  QMenu* gridGameSubmenu = nullptr;
  for (QAction* act : toolsPluginsMenu->actions()) {
    if (!act || act->isSeparator() || act->objectName() == QLatin1String("actionManagePlugins")) continue;
    if (act->menu() != nullptr) {
      ++pluginSubmenus;
      if (act->menu()->objectName().contains(QStringLiteral("org.test.gridgame")) ||
          act->text().contains(QStringLiteral("org.test.gridgame"))) {
        gridGameSubmenu = act->menu();
      }
    } else if (act->objectName().startsWith(QStringLiteral("pluginCmd_"))) {
      ++flatPluginActions;
    }
  }
  QCOMPARE(flatPluginActions, 0);
  QCOMPARE(pluginSubmenus, 1);
  QVERIFY2(gridGameSubmenu != nullptr, "Tools -> Plugins must create one submenu per owning plugin");
  QCOMPARE(gridGameSubmenu->actions().size(), 12);
  QVERIFY2(mw.findChild<QAction*>(QStringLiteral("pluginCmd_lua.keymap_fn_1")) == nullptr,
           "Synthetic keybind helper lua.keymap_fn_* must not clutter Tools -> Plugins");

  auto* cmd5Act = mw.findChild<QAction*>(QStringLiteral("pluginCmd_gridgame.cmd_5"));
  QVERIFY(cmd5Act != nullptr);
  cmd5Act->trigger();
  QApplication::processEvents();
  QCOMPARE(kstate.menuCmdCount, 1);
  QCOMPARE(kstate.lastMenuCmd, QStringLiteral("gridgame.cmd_5"));

  // Floating "popup" panel must be a top-level Qt::Tool window with title bar & close button chrome.
  gridlock_panel_desc_t pdesc{};
  pdesc.struct_size = sizeof(pdesc);
  pdesc.panel_key_utf8 = "floating_tool_chrome_test";
  pdesc.title_utf8 = "Floating Tool Chrome";
  pdesc.kind = GRIDLOCK_PANEL_CANVAS;
  pdesc.dock_area = GRIDLOCK_PANEL_DOCK_POPUP;
  uint64_t floatPanelId = 0u;
  QCOMPARE(api.ui->create_panel(api.host_ctx, &pdesc, &floatPanelId), GRIDLOCK_OK);
  QApplication::processEvents();
  auto* floatDlg = mw.findChild<QDialog*>(QStringLiteral("pluginFloatingPanel_floating_tool_chrome_test"));
  QVERIFY2(floatDlg != nullptr, "Floating popup panel must create a QDialog host");
  const Qt::WindowFlags fl = floatDlg->windowFlags();
  QVERIFY2((fl & Qt::WindowType_Mask) == Qt::Tool, "Floating panel must use Qt::Tool window type");
  QVERIFY2(fl.testFlag(Qt::WindowTitleHint), "Floating panel must have Qt::WindowTitleHint");
  QVERIFY2(fl.testFlag(Qt::WindowCloseButtonHint), "Floating panel must have Qt::WindowCloseButtonHint");
  QVERIFY2(!fl.testFlag(Qt::FramelessWindowHint), "Floating panel must not set Qt::FramelessWindowHint");
  QVERIFY2((fl & Qt::WindowType_Mask) != Qt::Popup, "Floating panel must not use Qt::Popup");
  auto* hdrTitle = floatDlg->findChild<QLabel*>(QStringLiteral("floatingPanelTitleLabel"));
  auto* closeBtn = floatDlg->findChild<QToolButton*>(QStringLiteral("floatingPanelCloseButton"));
  QVERIFY2(hdrTitle && hdrTitle->text() == QLatin1String("Floating Tool Chrome"), "Floating panel must show title header");
  QVERIFY2(closeBtn != nullptr, "Floating panel must expose #floatingPanelCloseButton");
  closeBtn->click();
  QApplication::processEvents();
  QVERIFY2(!mw.pluginManager()->hostBridge()->uiRegistry()->panelIds().contains(floatPanelId),
           "Clicking #floatingPanelCloseButton must destroy the floating panel");
}
