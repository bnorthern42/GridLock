/**
 * @file test_ui_splits.cpp
 * @brief Regression tests for dual-QTabWidget split panes, active-pane focus highlights,
 *        tab-header Move/Split/Close context actions, and ProjectExplorer Open/Split actions.
 */

#include "test_ui.hpp"

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QSignalSpy>
#include <QSplitter>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>
#include <QTreeView>

#include <memory>

#include <QJsonArray>
#include <QJsonObject>
#include <QMetaProperty>
#include <QPlainTextEdit>
#include <QSignalSpy>

#include "core/hpc/analysis/DeadlockAnalyzer.hpp"
#include "core/hpc/gdb/GdbRankCoordinator.hpp"
#include "core/hpc/gdb/LanguageExpressionHelper.hpp"
#include "core/hpc/memory/MemoryBoundsValidator.hpp"
#include "core/hpc/system/SlurmScriptBuilder.hpp"
#include "core/managers/ConfigManager.hpp"
#include "core/managers/DocsetManager.hpp"
#include "core/models/VariableFormatters.hpp"
#include "core/models/VariableTreeModel.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "core/utils/JsonRpcFramer.hpp"
#include "ui/views/disassembly/DisassemblyCfgBuilder.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"
#ifdef GRIDLOCK_HAS_QT_SQL
#include <QSqlDatabase>
#include <QSqlQuery>
#endif
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/calculator/CalculatorEngine.hpp"
#include "ui/dialogs/debugger/AttachProcessDialog.hpp"
#include "ui/dialogs/debugger/CheckpointDialog.hpp"
#include "ui/dialogs/debugger/SignalCatchpointDialog.hpp"
#include "ui/dialogs/graph/PointerGraphDialog.hpp"
#include "ui/dialogs/graph/PointerGraphNodeItem.hpp"
#include "ui/dialogs/plotter/ArrayPlotCanvas.hpp"
#include "ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "ui/dialogs/project/AboutDialog.hpp"
#include "ui/dialogs/project/ProjectWizard.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/utils/FileDialogHelper.hpp"
#include "ui/views/editor/CsvTablePreviewWidget.hpp"
#include "ui/views/disassembly/DisassemblyView.hpp"
#include "ui/views/editor/SourceCodeTypes.hpp"
#include "ui/views/editor/SourceCodeView.hpp"
#include "ui/widgets/console/HpcConsoleWidget.hpp"
#include "ui/widgets/explorer/ProjectExplorerWidget.hpp"

namespace {

bool writeSampleCpp(const QString& path, const QString& tag) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return false;
    }
    const QString text = QStringLiteral(
        "// %1\n"
        "int compute_%1(int rank) {\n"
        "  int value = rank * 2;\n"
        "  return value;\n"
        "}\n").arg(tag);
    f.write(text.toUtf8());
    return true;
}

bool triggerPopupMenuActionByName(const QString& actionObjectName) {
    if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
        for (QAction* act : menu->actions()) {
            if (act && act->objectName() == actionObjectName && act->isEnabled()) {
                menu->close();
                act->trigger();
                return true;
            }
        }
        menu->close();
    }
    return false;
}

}  // namespace

void TestMainWindowUI::testSplitTabBarsTabContextActionsAndProjectExplorerSplits() {
    QTemporaryDir tmpWs;
    QVERIFY(tmpWs.isValid());
    const QString alphaPath = tmpWs.filePath(QStringLiteral("alpha.cpp"));
    const QString betaPath = tmpWs.filePath(QStringLiteral("beta.cpp"));
    const QString gammaPath = tmpWs.filePath(QStringLiteral("gamma.cpp"));
    QVERIFY(writeSampleCpp(alphaPath, QStringLiteral("alpha")));
    QVERIFY(writeSampleCpp(betaPath, QStringLiteral("beta")));
    QVERIFY(writeSampleCpp(gammaPath, QStringLiteral("gamma")));

    auto& mw = gridlock::tests::acquireSharedMainWindow(1500, 900);
    mw.show();
    mw.activateWindow();
    QApplication::processEvents();

    auto* tabMgr = mw.editorTabManager();
    auto* explorer = mw.projectExplorerWidget();
    QVERIFY(tabMgr != nullptr && explorer != nullptr);
    tabMgr->clearAllTabs();
    QVERIFY(mw.switchWorkspaceDirectory(tmpWs.path()));
    QApplication::processEvents();

    auto* primaryTabs = tabMgr->primaryTabWidget();
    auto* secondaryTabs = tabMgr->secondaryTabWidget();
    QVERIFY(primaryTabs != nullptr && secondaryTabs != nullptr);
    QVERIFY(!tabMgr->isSplitActive() && !secondaryTabs->isVisible());

    // 1. Single primary tab with no split open disables "Move to Other Split".
    auto* alphaView = tabMgr->openFile(alphaPath);
    QVERIFY(alphaView != nullptr && primaryTabs->count() == 1);
    {
        QMenu singleMenu;
        tabMgr->populateTabBarContextMenu(&singleMenu, primaryTabs, 0);
        auto* moveAct = singleMenu.findChild<QAction*>(QStringLiteral("tabActionMoveToOtherSplit"));
        auto* closeOthersAct = singleMenu.findChild<QAction*>(QStringLiteral("tabActionCloseOtherTabs"));
        QVERIFY(moveAct != nullptr && !moveAct->isEnabled());
        QVERIFY(closeOthersAct != nullptr && !closeOthersAct->isEnabled());
    }

    // Open multiple tabs in the secondary split QTabWidget and verify independent tab bars & focus highlight.
    auto* secBeta = tabMgr->openFileInSplit(betaPath, Qt::Horizontal);
    auto* secGamma = tabMgr->openFileInSplit(gammaPath, Qt::Horizontal);
    QApplication::processEvents();
    QVERIFY(secBeta != nullptr && secGamma != nullptr);
    QVERIFY(tabMgr->isSplitActive());
    QCOMPARE(tabMgr->splitOrientation(), Qt::Horizontal);
    QVERIFY(secondaryTabs->isVisible() && secondaryTabs->tabBar()->isVisible());
    QCOMPARE(secondaryTabs->count(), 2);
    QCOMPARE(secondaryTabs->currentWidget(), secGamma);
    QCOMPARE(tabMgr->secondaryEditorView(), secGamma);
    QCOMPARE(tabMgr->focusedPane(), gridlock::ui::EditorTabManager::SplitPane::Secondary);
    QVERIFY(secondaryTabs->property("activeSplitPane").toBool());
    QVERIFY(!primaryTabs->property("activeSplitPane").toBool());

    // Switching focus to primary highlights primary pane while keeping secondary's selected tab intact.
    alphaView->setFocus();
    QApplication::processEvents();
    QCOMPARE(tabMgr->focusedPane(), gridlock::ui::EditorTabManager::SplitPane::Primary);
    QCOMPARE(tabMgr->currentSourceCodeView(), alphaView);
    QCOMPARE(QFileInfo(tabMgr->activeFilePath()).canonicalFilePath(), QFileInfo(alphaPath).canonicalFilePath());
    QVERIFY(primaryTabs->property("activeSplitPane").toBool());
    QVERIFY(!secondaryTabs->property("activeSplitPane").toBool());
    QCOMPARE(secondaryTabs->currentWidget(), secGamma);

    // Multi-tab coverage for clearAllExecutionLines(), rehighlightAllTabs(), and saveAllModifiedTabs().
    alphaView->highlightExecutionLine(2);
    secBeta->highlightExecutionLine(3);
    secGamma->highlightExecutionLine(4);
    tabMgr->rehighlightAllTabs();
    tabMgr->clearAllExecutionLines();
    QVERIFY(alphaView->executionLine() == -1 && secBeta->executionLine() == -1 && secGamma->executionLine() == -1);

    // Closing secondary tabs one by one hides secondaryTabWidget automatically when the last tab closes.
    emit secondaryTabs->tabCloseRequested(1);
    QApplication::processEvents();
    QVERIFY(tabMgr->isSplitActive() && secondaryTabs->count() == 1);
    emit secondaryTabs->tabCloseRequested(0);
    QApplication::processEvents();
    QVERIFY(!tabMgr->isSplitActive() && !secondaryTabs->isVisible() && secondaryTabs->count() == 0);
    QCOMPARE(tabMgr->focusedPane(), gridlock::ui::EditorTabManager::SplitPane::Primary);

    // 2. Editor tab-header right-click context actions: Move to Other Split, Open in Split Right,
    //    Close Other Tabs, and Close Tab.
    auto* betaPrimary = tabMgr->openFile(betaPath);
    auto* gammaPrimary = tabMgr->openFile(gammaPath);
    QVERIFY(betaPrimary != nullptr && gammaPrimary != nullptr && primaryTabs->count() == 3);

    // Make betaPrimary dirty, position cursor at (line 2, col 4), and set a breakpoint at line 3.
    betaPrimary->appendPlainText(QStringLiteral("// unsaved beta migration edit"));
    QVERIFY(betaPrimary->document()->isModified() && betaPrimary->document()->isUndoAvailable());
    {
        const QTextBlock blk = betaPrimary->document()->findBlockByNumber(1);
        QTextCursor cur(blk);
        cur.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, 4);
        betaPrimary->setTextCursor(cur);
    }
    const int expectedCursorPos = betaPrimary->textCursor().position();
    betaPrimary->toggleBreakpoint(3);
    QVERIFY(betaPrimary->hasBreakpoint(3));

    const int betaIdx = primaryTabs->indexOf(betaPrimary);
    QVERIFY(betaIdx >= 0);
    QVERIFY(primaryTabs->tabText(betaIdx).startsWith(QStringLiteral("● ")));

    // Trigger "Move to Other Split" via real tab-bar customContextMenuRequested popup.
    bool movedViaPopup = false;
    QTimer::singleShot(25, [&]() {
        movedViaPopup = triggerPopupMenuActionByName(QStringLiteral("tabActionMoveToOtherSplit"));
    });
    emit primaryTabs->tabBar()->customContextMenuRequested(primaryTabs->tabBar()->tabRect(betaIdx).center());
    QApplication::processEvents();
    QVERIFY(movedViaPopup);
    QCOMPARE(primaryTabs->count(), 2);
    QVERIFY(tabMgr->isSplitActive() && secondaryTabs->isVisible());
    QCOMPARE(secondaryTabs->count(), 1);
    // Exact same SourceCodeView* instance moved without disk reload; edits, cursor, undo, and breakpoint intact.
    QCOMPARE(tabMgr->secondaryEditorView(), betaPrimary);
    QVERIFY(betaPrimary->toPlainText().contains(QStringLiteral("// unsaved beta migration edit")));
    QVERIFY(betaPrimary->document()->isModified() && betaPrimary->document()->isUndoAvailable());
    QCOMPARE(betaPrimary->textCursor().position(), expectedCursorPos);
    QVERIFY(betaPrimary->hasBreakpoint(3));
    QVERIFY(secondaryTabs->tabText(0).startsWith(QStringLiteral("● ")));

    // Move betaPrimary back to primary via secondary tab-bar context menu -> secondary auto-hides!
    bool movedBackViaPopup = false;
    QTimer::singleShot(25, [&]() {
        movedBackViaPopup = triggerPopupMenuActionByName(QStringLiteral("tabActionMoveToOtherSplit"));
    });
    emit secondaryTabs->tabBar()->customContextMenuRequested(secondaryTabs->tabBar()->tabRect(0).center());
    QApplication::processEvents();
    QVERIFY(movedBackViaPopup);
    QVERIFY(!tabMgr->isSplitActive() && !secondaryTabs->isVisible());
    QCOMPARE(primaryTabs->count(), 3);
    QVERIFY(primaryTabs->indexOf(betaPrimary) >= 0);
    QVERIFY(betaPrimary->toPlainText().contains(QStringLiteral("// unsaved beta migration edit")));

    // Trigger "Open in Split Right" on modified alphaView -> secondary gets a seeded synchronized split tab.
    alphaView->appendPlainText(QStringLiteral("// unsaved alpha split seed"));
    const int alphaIdx = primaryTabs->indexOf(alphaView);
    QVERIFY(alphaIdx >= 0);
    bool openedSplitCopy = false;
    QTimer::singleShot(25, [&]() {
        openedSplitCopy = triggerPopupMenuActionByName(QStringLiteral("tabActionOpenInSplitRight"));
    });
    emit primaryTabs->tabBar()->customContextMenuRequested(primaryTabs->tabBar()->tabRect(alphaIdx).center());
    QApplication::processEvents();
    QVERIFY(openedSplitCopy && tabMgr->isSplitActive());
    QCOMPARE(tabMgr->viewsForFile(alphaPath).size(), 2);
    QVERIFY(tabMgr->secondaryEditorView() != nullptr && tabMgr->secondaryEditorView() != alphaView);
    QVERIFY(tabMgr->secondaryEditorView()->toPlainText().contains(QStringLiteral("// unsaved alpha split seed")));

    // Trigger "Close Other Tabs" on primary keeping alphaView (discarding unsaved edits on betaPrimary).
    int discardPrompts = 0;
    tabMgr->setUnsavedPromptHandler([&](const QString&) {
        ++discardPrompts;
        return QMessageBox::Discard;
    });
    bool closedOthers = false;
    QTimer::singleShot(25, [&]() {
        closedOthers = triggerPopupMenuActionByName(QStringLiteral("tabActionCloseOtherTabs"));
    });
    emit primaryTabs->tabBar()->customContextMenuRequested(primaryTabs->tabBar()->tabRect(alphaIdx).center());
    QApplication::processEvents();
    QVERIFY(closedOthers && discardPrompts >= 1);
    QCOMPARE(primaryTabs->count(), 1);
    QCOMPARE(primaryTabs->widget(0), alphaView);

    // Trigger "Close Tab" on secondary -> closes split tab and hides secondary pane.
    bool closedSplitTab = false;
    QTimer::singleShot(25, [&]() {
        closedSplitTab = triggerPopupMenuActionByName(QStringLiteral("tabActionCloseTab"));
    });
    emit secondaryTabs->tabBar()->customContextMenuRequested(secondaryTabs->tabBar()->tabRect(0).center());
    QApplication::processEvents();
    QVERIFY(closedSplitTab && !tabMgr->isSplitActive() && !secondaryTabs->isVisible());

    // Reset alphaView clean for ProjectExplorer split tests.
    alphaView->document()->setModified(false);
    tabMgr->clearAllTabs();
    QApplication::processEvents();

    // 3. ProjectExplorer right-click file actions: Open in New Tab, Split Right, Split Down.
    QTreeView* tree = explorer->fileTreeView();
    QVERIFY(tree != nullptr);
    QModelIndex betaModelIdx;
    QModelIndex gammaModelIdx;
    QModelIndex alphaModelIdx;
    QTRY_VERIFY_WITH_TIMEOUT((alphaModelIdx = explorer->modelIndexForFilePath(alphaPath)).isValid(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT((betaModelIdx = explorer->modelIndexForFilePath(betaPath)).isValid(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT((gammaModelIdx = explorer->modelIndexForFilePath(gammaPath)).isValid(), 5000);

    // Verify populateTreeContextMenu exposes all three file open/split actions on a file node.
    {
        QMenu fileMenu;
        explorer->populateTreeContextMenu(&fileMenu, alphaModelIdx);
        auto* openAct = fileMenu.findChild<QAction*>(QStringLiteral("explorerOpenInNewTabAction"));
        auto* splitRightAct = fileMenu.findChild<QAction*>(QStringLiteral("explorerSplitRightAction"));
        auto* splitDownAct = fileMenu.findChild<QAction*>(QStringLiteral("explorerSplitDownAction"));
        QVERIFY(openAct != nullptr && splitRightAct != nullptr && splitDownAct != nullptr);

        openAct->trigger();
        QApplication::processEvents();
        QCOMPARE(primaryTabs->count(), 1);
        QCOMPARE(QFileInfo(tabMgr->activeFilePath()).canonicalFilePath(), QFileInfo(alphaPath).canonicalFilePath());
    }

    // Trigger "Split Right" on beta.cpp and "Split Down" on gamma.cpp from ProjectExplorer context menu.
    {
        QMenu betaMenu;
        explorer->populateTreeContextMenu(&betaMenu, betaModelIdx);
        auto* splitRightAct = betaMenu.findChild<QAction*>(QStringLiteral("explorerSplitRightAction"));
        QVERIFY(splitRightAct != nullptr);
        splitRightAct->trigger();
        QApplication::processEvents();
        QVERIFY(tabMgr->isSplitActive() && secondaryTabs->isVisible());
        QCOMPARE(tabMgr->splitOrientation(), Qt::Horizontal);
        QCOMPARE(secondaryTabs->count(), 1);
        QCOMPARE(QFileInfo(tabMgr->secondaryEditorView()->currentFile()).canonicalFilePath(),
                 QFileInfo(betaPath).canonicalFilePath());
    }
    {
        QMenu gammaMenu;
        explorer->populateTreeContextMenu(&gammaMenu, gammaModelIdx);
        auto* splitDownAct = gammaMenu.findChild<QAction*>(QStringLiteral("explorerSplitDownAction"));
        QVERIFY(splitDownAct != nullptr);
        splitDownAct->trigger();
        QApplication::processEvents();
        QVERIFY(tabMgr->isSplitActive() && secondaryTabs->isVisible());
        QCOMPARE(tabMgr->splitOrientation(), Qt::Vertical);
        QCOMPARE(secondaryTabs->count(), 2);
        QCOMPARE(QFileInfo(tabMgr->secondaryEditorView()->currentFile()).canonicalFilePath(),
                 QFileInfo(gammaPath).canonicalFilePath());
    }

    tabMgr->setUnsavedPromptHandler(nullptr);
    mw.hide();
}

void TestMainWindowUI::testCoordinatorSwitchDialogSafetyAndSplitPreviewCleanup() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString prevEngine = cfg.debuggerEngine();
    struct EngineRestoreGuard {
        gridlock::core::ConfigManager& cfg;
        QString prev;
        ~EngineRestoreGuard() { cfg.setDebuggerEngine(prev); }
    } engineGuard{cfg, prevEngine};

    // 1. Coordinator swap safety across modeless dialogs, VariablesDockWidget, and direct ~MainWindow().
    {
        cfg.setDebuggerEngine(QStringLiteral("gdb"));
        auto mw = std::make_unique<gridlock::ui::MainWindow>();
        mw->resize(1400, 860);
        mw->show();
        QApplication::processEvents();

        mw->openPointerGraphVisualizer();
        mw->openArrayPlotter();
        mw->openProcessCheckpoints();
        mw->openSignalsAndCatchpoints();
        QApplication::processEvents();

        auto* ptrGraph = mw->findChild<gridlock::ui::PointerGraphDialog*>();
        auto* arrayPlot = mw->findChild<gridlock::ui::ArrayPlotDialog*>();
        auto* checkpointDlg = mw->findChild<gridlock::ui::CheckpointDialog*>();
        auto* varsDock = mw->findChild<gridlock::VariablesDockWidget*>();
        QVERIFY(ptrGraph != nullptr);
        QVERIFY(arrayPlot != nullptr);
        QVERIFY(checkpointDlg != nullptr);
        QVERIFY(varsDock != nullptr);

        // Switch backend engine GDB -> LLDB-DAP -> GDB while dialogs and VariablesDockWidget remain open.
        cfg.setDebuggerEngine(QStringLiteral("lldb-dap"));
        mw->syncCoordinatorWithConfig();
        QApplication::processEvents();

        ptrGraph->setFocusedRank(0);
        arrayPlot->setFocusedRank(0);
        checkpointDlg->setFocusedRank(0);

        cfg.setDebuggerEngine(QStringLiteral("gdb"));
        mw->syncCoordinatorWithConfig();
        QApplication::processEvents();

        ptrGraph->setFocusedRank(0);
        arrayPlot->setFocusedRank(0);
        checkpointDlg->setFocusedRank(0);

        // Guarded CheckpointDialog operations when coordinator is cleared (D-107).
        checkpointDlg->setCoordinator(nullptr);
        QVERIFY(!checkpointDlg->createCheckpointNow(true));
        QVERIFY(!checkpointDlg->restoreCheckpointWithConfirm(0, 1, true));
        QVERIFY(!checkpointDlg->deleteCheckpointWithConfirm(0, 1, true));

        // Destroy MainWindow directly without closeEvent() to verify ~MainWindow() runs
        // shutdownActiveSessionSync() before releasing m_ownedCoordinator (D-006).
        mw.reset();
        QApplication::processEvents();
    }

    // 2. Split-pane CSV preview cleanup (D-105, D-106) and secondary-pane file deletion (D-248).
    {
        QTemporaryDir tmpWs;
        QVERIFY(tmpWs.isValid());
        const QString alphaPath = tmpWs.filePath(QStringLiteral("alpha.cpp"));
        const QString secOnlyPath = tmpWs.filePath(QStringLiteral("secondary_only.cpp"));
        const QString csvPath = tmpWs.filePath(QStringLiteral("big_preview.csv"));
        QVERIFY(writeSampleCpp(alphaPath, QStringLiteral("alpha")));
        QVERIFY(writeSampleCpp(secOnlyPath, QStringLiteral("secondary_only")));

        {
            QFile csvFile(csvPath);
            QVERIFY(csvFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
            csvFile.write("rank,step,residual,energy\n");
            const QByteArray row = "0,1000,1.23456789e-05,98765.43210987\n";
            const qint64 targetBytes = gridlock::ui::EditorTabManager::kLargeCsvPreviewThresholdBytes + 8192;
            while (csvFile.size() < targetBytes) {
                csvFile.write(row);
            }
            csvFile.close();
        }

        gridlock::ui::MainWindow mw;
        mw.resize(1400, 860);
        mw.show();
        QApplication::processEvents();

        auto* tabMgr = mw.editorTabManager();
        auto* explorer = mw.projectExplorerWidget();
        QVERIFY(tabMgr != nullptr && explorer != nullptr);
        tabMgr->clearAllTabs();
        QVERIFY(mw.switchWorkspaceDirectory(tmpWs.path()));
        QApplication::processEvents();

        auto* primaryTabs = tabMgr->primaryTabWidget();
        auto* secondaryTabs = tabMgr->secondaryTabWidget();
        QVERIFY(primaryTabs != nullptr && secondaryTabs != nullptr);

        QVERIFY(tabMgr->openFile(alphaPath) != nullptr);
        // Large CSV opens in CsvTablePreviewWidget (openFile returns nullptr for preview-only tabs).
        QCOMPARE(tabMgr->openFile(csvPath), static_cast<gridlock::ui::SourceCodeView*>(nullptr));
        QVERIFY(tabMgr->hasOpenPreviewTab(csvPath));
        QCOMPARE(primaryTabs->count(), 2);

        // Move CSV preview tab to secondary split, focus via openFile(), then close secondary tab (D-105).
        const int csvPrimaryIdx = primaryTabs->count() - 1;
        QVERIFY(tabMgr->moveTabToOtherSplit(primaryTabs, csvPrimaryIdx));
        QVERIFY(tabMgr->isSplitActive());
        QCOMPARE(secondaryTabs->count(), 1);
        QCOMPARE(tabMgr->openFile(csvPath), static_cast<gridlock::ui::SourceCodeView*>(nullptr));
        QCOMPARE(tabMgr->focusedPane(), gridlock::ui::EditorTabManager::SplitPane::Secondary);

        QVERIFY(tabMgr->closeTabInPane(secondaryTabs, 0));
        QApplication::processEvents();
        QVERIFY(!tabMgr->hasOpenPreviewTab(csvPath));
        QVERIFY(!tabMgr->isSplitActive());

        // Reopen CSV preview, move to secondary split again, and close via closeSplit() (D-106).
        QCOMPARE(tabMgr->openFile(csvPath), static_cast<gridlock::ui::SourceCodeView*>(nullptr));
        QVERIFY(tabMgr->hasOpenPreviewTab(csvPath));
        QVERIFY(tabMgr->moveTabToOtherSplit(primaryTabs, primaryTabs->count() - 1));
        QVERIFY(tabMgr->isSplitActive());
        tabMgr->closeSplit();
        QApplication::processEvents();
        QVERIFY(!tabMgr->hasOpenPreviewTab(csvPath));
        QVERIFY(!tabMgr->isSplitActive());

        // Open a file exclusively in the secondary split and verify fileDeleted closes it (D-248).
        auto* secView = tabMgr->openFileInSplit(secOnlyPath, Qt::Horizontal);
        QVERIFY(secView != nullptr && tabMgr->isSplitActive());
        QVERIFY(tabMgr->openViews().contains(secView));
        emit explorer->fileDeleted(secOnlyPath);
        QApplication::processEvents();
        QVERIFY(tabMgr->viewsForFile(secOnlyPath).isEmpty());
        QVERIFY(!tabMgr->isSplitActive());

        mw.close();
    }

    // 3. PluginHostBridge destructor reclaims unfreed host-owned allocations (D-103).
    {
        gridlock::core::plugins::PluginHostBridge bridge;
        gridlock::core::plugins::PluginBindingContext ctx;
        ctx.bridge = &bridge;
        ctx.pluginId = QStringLiteral("test.reclaim.dtor");
        const gridlock_host_api_t api = bridge.makeHostApi(&ctx);
        void* block = api.core->alloc_bytes(api.host_ctx, 64u);
        QVERIFY(block != nullptr);
        QCOMPARE(bridge.liveAllocationCount(), 1);
        // Intentionally leave `block` allocated so ~PluginHostBridge() reclaims it cleanly.
    }
}

void TestMainWindowUI::testMetaObjectContractsModelBoundsAndNumericSafety() {
    // 1. Verify newly MOC-enabled Q_OBJECT classes, Q_INVOKABLE reloadStyle(), and Q_PROPERTY NOTIFY/FINAL.
    {
        gridlock::ui::AboutDialog aboutDlg;
        QCOMPARE(QString::fromLatin1(aboutDlg.metaObject()->className()),
                 QStringLiteral("gridlock::ui::AboutDialog"));
        QVERIFY(qobject_cast<gridlock::ui::AboutDialog*>(static_cast<QObject*>(&aboutDlg)) != nullptr);

        gridlock::ui::dialogs::ProjectWizard projWiz;
        QCOMPARE(QString::fromLatin1(projWiz.metaObject()->className()),
                 QStringLiteral("gridlock::ui::dialogs::ProjectWizard"));
        QVERIFY(QMetaObject::invokeMethod(&projWiz, "reloadStyle"));

        gridlock::ui::AttachProcessDialog attachDlg;
        QCOMPARE(QString::fromLatin1(attachDlg.metaObject()->className()),
                 QStringLiteral("gridlock::ui::AttachProcessDialog"));

        gridlock::ui::HpcConsoleWidget hpcConsole;
        QCOMPARE(QString::fromLatin1(hpcConsole.metaObject()->className()),
                 QStringLiteral("gridlock::ui::HpcConsoleWidget"));

        gridlock::ui::PointerGraphNodeItem pgItem(
            QStringLiteral("head"), QStringLiteral("Node *"), QStringLiteral("0x1000"), {});
        QCOMPARE(QString::fromLatin1(pgItem.metaObject()->className()),
                 QStringLiteral("gridlock::ui::PointerGraphNodeItem"));

        QWidget navBar;
        auto* ribbonFilter = new gridlock::ui::DynamicAddressRibbonFilter(&navBar, [](uint64_t) {});
        QCOMPARE(QString::fromLatin1(ribbonFilter->metaObject()->className()),
                 QStringLiteral("gridlock::ui::DynamicAddressRibbonFilter"));
        QCOMPARE(gridlock::ui::DynamicAddressRibbonFilter::fromNavBar(&navBar), ribbonFilter);

        gridlock::ui::DisassemblyView disasmView;
        auto* disasmEdit = disasmView.findChild<gridlock::ui::DisassemblyTextEdit*>();
        auto* branchGutter = disasmView.findChild<gridlock::ui::BranchFlowGutter*>();
        QVERIFY(disasmEdit != nullptr && branchGutter != nullptr);
        QCOMPARE(QString::fromLatin1(disasmEdit->metaObject()->className()),
                 QStringLiteral("gridlock::ui::DisassemblyTextEdit"));
        QCOMPARE(QString::fromLatin1(branchGutter->metaObject()->className()),
                 QStringLiteral("gridlock::ui::BranchFlowGutter"));

        gridlock::ui::SourceCodeView srcView;
        auto* lineArea = srcView.findChild<gridlock::ui::LineNumberArea*>();
        QVERIFY(lineArea != nullptr);
        QCOMPARE(QString::fromLatin1(lineArea->metaObject()->className()),
                 QStringLiteral("gridlock::ui::LineNumberArea"));

        gridlock::ui::SignalCatchpointDialog sigDlg;
        QVERIFY(QMetaObject::invokeMethod(&sigDlg, "reloadStyle", Qt::DirectConnection));

        gridlock::GdbRankCoordinator coord;
        gridlock::core::DeadlockAnalyzer analyzer(&coord);
        const int propIdx = analyzer.metaObject()->indexOfProperty("lastDiagnosticAlert");
        QVERIFY(propIdx >= 0);
        const QMetaProperty prop = analyzer.metaObject()->property(propIdx);
        QVERIFY(prop.hasNotifySignal());
        QVERIFY(prop.isFinal());
    }

    // 2. Verify VariableTreeModel filtered DAP child insertion counts, stale ref guard, and path formatting.
    {
        gridlock::GdbRankCoordinator coord;
        gridlock::VariableTreeModel model(&coord);
        QSignalSpy insertSpy(&model, &QAbstractItemModel::rowsInserted);

        // Top-level struct with variablesReference = 10.
        QJsonArray topVars{
            QJsonObject{{QStringLiteral("name"), QStringLiteral("obj")},
                        {QStringLiteral("value"), QStringLiteral("{...}")},
                        {QStringLiteral("type"), QStringLiteral("MyStruct * const")},
                        {QStringLiteral("variablesReference"), 10}}};
        model.onLocalsUpdated(0, 0, topVars);
        QCOMPARE(model.rowCount(), 1);
        const QModelIndex objIdx = model.index(0, 0);

        // Child payload contains 1 duplicate ("x") and 1 "@entry" item out of 4 entries -> 2 real rows inserted.
        QJsonArray childVars{
            QJsonObject{{QStringLiteral("name"), QStringLiteral("x")},
                        {QStringLiteral("value"), QStringLiteral("1")},
                        {QStringLiteral("type"), QStringLiteral("int")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("x@entry")},
                        {QStringLiteral("value"), QStringLiteral("0")},
                        {QStringLiteral("type"), QStringLiteral("int")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("x")},
                        {QStringLiteral("value"), QStringLiteral("1")},
                        {QStringLiteral("type"), QStringLiteral("int")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("y")},
                        {QStringLiteral("value"), QStringLiteral("2")},
                        {QStringLiteral("type"), QStringLiteral("int")}}};
        model.onLocalsUpdated(0, 10, childVars);
        QCOMPARE(model.rowCount(objIdx), 2);
        QCOMPARE(insertSpy.count(), 1);
        QCOMPARE(insertSpy.first().at(1).toInt(), 0);
        QCOMPARE(insertSpy.first().at(2).toInt(), 1);

        // Stale child response (parentVarRef = 999 not in tree and != m_activeLocalsVarRef) must be ignored.
        model.onLocalsUpdated(0, 999, childVars);
        QCOMPARE(model.rowCount(), 1);

        // Verify buildNodeExpressionPath() skips public/private/protected and handles cv-qualified pointers + deref subscript.
        gridlock::VariableNode root;
        gridlock::VariableNode ptrNode(QStringLiteral("p"), QStringLiteral("Node * const"), QStringLiteral("0x10"), QString(), 1, 0, &root);
        gridlock::VariableNode accessNode(QStringLiteral("public"), QString(), QString(), QString(), 1, 0, &ptrNode);
        gridlock::VariableNode valNode(QStringLiteral("val"), QStringLiteral("int"), QStringLiteral("42"), QString(), 0, 0, &accessNode);
        QCOMPARE(gridlock::models::buildNodeExpressionPath(&valNode, &root), QStringLiteral("p->val"));

        gridlock::VariableNode derefNode(QStringLiteral("*p"), QStringLiteral("int[4]"), QStringLiteral("{...}"), QString(), 1, 0, &ptrNode);
        gridlock::VariableNode elemNode(QStringLiteral("[2]"), QStringLiteral("int"), QStringLiteral("7"), QString(), 0, 0, &derefNode);
        QCOMPARE(gridlock::models::buildNodeExpressionPath(&elemNode, &root), QStringLiteral("(*(p))[2]"));

        // CsvVirtualTableModel::closeFile() emits modelReset cleanly.
        gridlock::ui::CsvVirtualTableModel csvModel;
        QSignalSpy resetSpy(&csvModel, &QAbstractItemModel::modelReset);
        csvModel.closeFile();
        QCOMPARE(resetSpy.count(), 1);
    }

    // 3. Verify CalculatorEngine 2^63 float safety, rotateLeft/Right bounds, and slice math.
    {
        gridlock::ui::calc_engine::EvalResult res;
        QString calcErr;
        QVERIFY(gridlock::ui::calc_engine::evaluate(
            QStringLiteral("9223372036854775808.0"), 0ULL, 64, true, 0.0, false, &res, &calcErr));
        QVERIFY(res.isFloat);
        QCOMPARE(gridlock::ui::calc_engine::rotateLeft(0x1ULL, 0, 3), uint64_t{0});
        QCOMPARE(gridlock::ui::calc_engine::rotateRight(0x1ULL, 0, 3), uint64_t{0});
        QCOMPARE(gridlock::ui::calc_engine::rotateLeft(0x1ULL, 128, 1), uint64_t{2});

        const auto bigSlice = gridlock::ui::parseArraySliceExpression(QStringLiteral("arr[0:2147483647:2]"));
        QVERIFY(bigSlice.hasSlice);
        QCOMPARE(bigSlice.count, 1073741824);

        QCOMPARE(gridlock::format2DArraySliceExpression(QStringLiteral("mat"), 1, 3, 2, 4, gridlock::SourceLanguage::Cpp),
                 QStringLiteral("mat[1:3][2:5]"));
        QString base;
        int off = 0, cnt = 0, str = 0, rows = 0, cols = 0, rOff = 0, cOff = 0;
        QVERIFY(gridlock::parseFortranSliceSuffix(
            QStringLiteral("mat(2:5, 3:6)"), &base, &off, &cnt, &str, &rows, &cols, &rOff, &cOff));
        QCOMPARE(off, 1);
        QCOMPARE(cnt, 16);
        QCOMPARE(rows, 4);
        QCOMPARE(cols, 4);
        QCOMPARE(rOff, 1);
        QCOMPARE(cOff, 2);
    }
}

void TestMainWindowUI::testSecurityPersistenceSqlNewOnlyAndFramerBounds() {
    // 1. Parameterized docset SQL search with quotes/'%' & path traversal containment.
#ifdef GRIDLOCK_HAS_QT_SQL
    {
        QTemporaryDir dsRoot;
        QVERIFY(dsRoot.isValid());
        const QString bundleDir = dsRoot.filePath(QStringLiteral("Test.docset"));
        const QString docsDir = bundleDir + QStringLiteral("/Contents/Resources/Documents");
        QVERIFY(QDir().mkpath(docsDir));
        {
            QFile okHtml(docsDir + QStringLiteral("/entry.html"));
            QVERIFY(okHtml.open(QIODevice::WriteOnly | QIODevice::Text));
            okHtml.write("<html><body><p>Safe Doc</p></body></html>");
        }
        const QString dbPath = bundleDir + QStringLiteral("/Contents/Resources/docSet.dsidx");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("test_ds_sec"));
            db.setDatabaseName(dbPath);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec(QStringLiteral("CREATE TABLE searchIndex(id INTEGER PRIMARY KEY, name TEXT, type TEXT, path TEXT);")));
            QVERIFY(q.exec(QStringLiteral("INSERT INTO searchIndex(name, type, path) VALUES ('alpha_item', 'Function', 'entry.html');")));
            QVERIFY(q.exec(QStringLiteral("INSERT INTO searchIndex(name, type, path) VALUES ('100%exact', 'Function', 'entry.html');")));
            db.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("test_ds_sec"));

        auto& dm = gridlock::core::DocsetManager::instance();
        dm.setDocsetDirectory(dsRoot.path());
        // Querying "'" must not cause SQL syntax error; querying "%" must only match literal "%", not "alpha_item".
        const auto quoteRes = dm.search(QStringLiteral("'"), QStringLiteral("Test"));
        QVERIFY(quoteRes.isEmpty());
        const auto pctRes = dm.search(QStringLiteral("%"), QStringLiteral("Test"));
        QCOMPARE(pctRes.size(), 1);
        QCOMPARE(pctRes.first().first, QStringLiteral("100%exact"));
        QVERIFY(!dm.getEntryHtmlForPath(docsDir + QStringLiteral("/entry.html")).isEmpty());
        QVERIFY(dm.getEntryHtmlForPath(docsDir + QStringLiteral("/../../../../etc/passwd")).isEmpty());
    }
#endif

    // 2. ProjectExplorerWidget::createNewFile() NewOnly non-truncation & malformed TOML preservation.
    {
        QTemporaryDir wsDir;
        QVERIFY(wsDir.isValid());
        gridlock::ui::ProjectExplorerWidget explorer;
        QVERIFY(explorer.createNewFile(wsDir.path(), QStringLiteral("keep.cpp")));
        const QString keepPath = wsDir.filePath(QStringLiteral("keep.cpp"));
        {
            QFile f(keepPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
            f.write("// original_content\n");
        }
        QVERIFY(!explorer.createNewFile(wsDir.path(), QStringLiteral("keep.cpp")));
        QVERIFY(!explorer.createNewFile(wsDir.path(), QStringLiteral("../escape.cpp")));
        {
            QFile f(keepPath);
            QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
            QCOMPARE(QString::fromUtf8(f.readAll()), QStringLiteral("// original_content\n"));
        }

        // Malformed .gridlock/workspace.toml must be backed up to .bak and not overwritten.
        QDir(wsDir.path()).mkpath(QStringLiteral(".gridlock"));
        const QString wf = wsDir.filePath(QStringLiteral(".gridlock/workspace.toml"));
        {
            QFile badToml(wf);
            QVERIFY(badToml.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
            badToml.write("invalid = [unclosed\n");
        }
        auto& cfg = gridlock::core::ConfigManager::instance();
        const QString prevWs = cfg.workspacePath();
        cfg.setWorkspace(wsDir.path());
        cfg.saveBreakpoints({{keepPath, QSet<int>{10}}}, QStringLiteral("/tmp/app"));
        cfg.setWorkspace(prevWs);
        QVERIFY(QFileInfo::exists(wf + QStringLiteral(".bak")));
        {
            QFile checkToml(wf);
            QVERIFY(checkToml.open(QIODevice::ReadOnly | QIODevice::Text));
            QCOMPARE(QString::fromUtf8(checkToml.readAll()), QStringLiteral("invalid = [unclosed\n"));
        }
    }

    // 3. SlurmScriptBuilder banner safety, MemoryBoundsValidator sizing, and JsonRpcFramer header cap.
    QCOMPARE(gridlock::core::SlurmScriptBuilder::parseJobIdFromSbatchStdout(QStringLiteral("Warning: retrying in 42s")), -1);
    QCOMPARE(gridlock::core::SlurmScriptBuilder::parseJobIdFromSbatchStdout(QStringLiteral("Submitted batch job 98765\n")), 98765);

    {
        gridlock::VariableNode ptrNode(QStringLiteral("buf"), QStringLiteral("const double *"), QStringLiteral("0x10000"));
        ptrNode.memoryBaseAddress = 0x10000ULL;
        ptrNode.memoryAllocatedBytes = 24u;
        std::string warn;
        QVERIFY(gridlock::hpc::MemoryBoundsValidator::isSafeToRender(&ptrNode, 1, 3, warn));
        QVERIFY(!gridlock::hpc::MemoryBoundsValidator::isSafeToRender(&ptrNode, 1, 4, warn));
    }

    {
        gridlock::core::JsonRpcFramer framer;
        const QByteArray oversizedHdr =
            QByteArray("X-Pad: ") +
            QByteArray(gridlock::core::JsonRpcFramer::kMaxHeaderBlockBytes + 32, 'A') +
            QByteArray("\r\nContent-Length: 2\r\n\r\n{}");
        const auto res = framer.feed(oversizedHdr);
        QVERIFY(res.payloads.isEmpty());
        QVERIFY(!res.errors.isEmpty());
        QCOMPARE(framer.bufferedBytes(), qsizetype{0});
    }

    // 4. Prompt 361A regressions: RIP-relative xref next-insn base, nested-template patch listing,
    //    word-wrap SourceCodeView line mapping, and symbol-first seek ("add") without re-entrancy lock.
    {
        const QString asmText = QStringLiteral(
            "0x00401157 <main+55>: movsd xmm0, qword [rip+0xea9]\n"
            "0x0040115f <main+63>: ret\n");
        const auto cfg = gridlock::ui::buildDisassemblyCfg(asmText);
        QVERIFY(!cfg.xrefs.isEmpty());
        QCOMPARE(cfg.xrefs.first().toAddress, static_cast<uint64_t>(0x0040115fULL + 0xea9ULL));
    }
    {
        gridlock::ui::DisassemblyView dv;
        dv.updateDisassembly(QStringLiteral("0x00401200 <std::vector<int>+0x0>: nop\n"));
        dv.patchInstruction(0x00401200ULL, QStringLiteral("c3"));
        QVERIFY(dv.toPlainText().contains(QStringLiteral("; [PATCHED]")));
    }
    {
        gridlock::ui::SourceCodeView sv;
        sv.setWordWrapMode(QTextOption::WrapAnywhere);
        sv.resize(120, 200);
        sv.setSourceCode(QString(100, QLatin1Char('x')) + QStringLiteral("\nint y = 2;\n"));
        sv.highlightCurrentLine(2);
        QCOMPARE(sv.textCursor().blockNumber(), 1);
    }
    {
        auto& mw = gridlock::tests::acquireSharedMainWindow();
        auto* pe = mw.findChild<gridlock::ui::ProjectExplorerWidget*>();
        QVERIFY(pe != nullptr);
        pe->setSymbols({{QStringLiteral("add"), 0x00401234ULL, 16}});
        QSignalSpy symSpy(pe, &gridlock::ui::ProjectExplorerWidget::symbolAddressSelected);
        mw.seekToAddressOrExpression(QStringLiteral("add"));
        QCOMPARE(symSpy.count(), 1);
        QCOMPARE(symSpy.takeFirst().at(0).toULongLong(), static_cast<uint64_t>(0x00401234ULL));
        mw.setWorkspacePerspective(gridlock::ui::MainWindow::WorkspacePerspective::Binary);
        QCOMPARE(mw.workspacePerspectiveKind(), gridlock::ui::MainWindow::WorkspacePerspective::Binary);
        QCOMPARE(gridlock::ui::HpcConsoleWidget::viewModeFromString(u"raw"), gridlock::ui::HpcConsoleWidget::PackageViewMode::Raw);
        QVERIFY(gridlock::ui::gutterMarkerStateFromString(u"ConditionalBreakpoint") == gridlock::ui::GutterMarkerState::ConditionalBreakpoint);
        QCOMPARE(gridlock::core::ThemeManager::polarityForTheme(u"daylight_light"), gridlock::core::managers::ThemePolarity::Light);
        QCOMPARE(gridlock::core::ThemeManager::polarityForTheme(u"gridlock_slate"), gridlock::core::managers::ThemePolarity::Dark);
        QCOMPARE(gridlock::core::ThemeManager::builtinThemeFromString(u"tokyo_night"), gridlock::core::managers::BuiltinThemeId::TokyoNight);
        QVERIFY(!gridlock::core::ThemeManager::builtinThemeFromString(u"custom_user_theme").has_value());
    }
}
