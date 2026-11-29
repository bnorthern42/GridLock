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

#include "core/managers/ConfigManager.hpp"
#include "core/plugins/PluginHostBridge.hpp"
#include "ui/EditorTabManager.hpp"
#include "ui/dialogs/debugger/CheckpointDialog.hpp"
#include "ui/dialogs/graph/PointerGraphDialog.hpp"
#include "ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "ui/docks/VariablesDockWidget.hpp"
#include "ui/mainwindow/MainWindow.hpp"
#include "ui/views/SourceCodeView.hpp"
#include "ui/widgets/ProjectExplorerWidget.hpp"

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

    gridlock::ui::MainWindow mw;
    mw.resize(1500, 900);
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
    mw.close();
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
        const GridLockHostApi api = bridge.makeHostApi(&ctx);
        void* block = api.alloc_bytes(api.host_ctx, 64u);
        QVERIFY(block != nullptr);
        QCOMPARE(bridge.liveAllocationCount(), 1);
        // Intentionally leave `block` allocated so ~PluginHostBridge() reclaims it cleanly.
    }
}
