/** @file test_ui_aux.cpp @brief Companion translation unit for TestMainWindowUI integration tests. */
#include "test_ui.hpp"
#include "ui/views/memory/MemoryProfilerWidget.hpp"
#include "ui/dialogs/graph/PointerGraphDialog.hpp"
#include "ui/widgets/explorer/FileIconProvider.hpp"
#include <cmath>
#include <QtWidgets>
#include <QtTest/QtTest>

#include "../../src/core/hpc/gdb/GdbRankCoordinator.hpp"
#include "../../src/core/managers/ConfigManager.hpp"
#include "../../src/core/managers/SessionManager.hpp"
#include "../../src/core/managers/ThemeManager.hpp"
#include "../../src/core/plugins/PluginManager.hpp"
#include "../../src/core/lsp/ClangdLspClient.hpp"
#include "../../src/core/utils/CliParser.hpp"
#include "../../src/core/binary/ElfBinaryInspector.hpp"
#include "../../src/ui/EditorTabManager.hpp"
#include "../../src/ui/widgets/console/GdbConsoleWidget.hpp"
#include "../../src/ui/mainwindow/MainWindow.hpp"
#include "../../src/ui/dialogs/preferences/PreferencesDialog.hpp"
#include "../../src/ui/dialogs/plotter/ArrayPlotDialog.hpp"
#include "../../src/ui/dialogs/project/ProjectSettingsDialog.hpp"
#include "../../src/ui/dialogs/project/ProjectWizard.hpp"
#include "../../src/ui/dialogs/debugger/AttachProcessDialog.hpp"
#include "../../src/ui/dialogs/debugger/ConditionalBreakpointDialog.hpp"
#include "../../src/ui/dialogs/debugger/XrefInspectorDialog.hpp"
#include "../../src/ui/docks/TerminalDockWidget.hpp"
#include "../../src/ui/docks/VariablesDockWidget.hpp"
#include "../../src/ui/views/disassembly/DisassemblyView.hpp"
#include "../../src/ui/views/memory/MemView.hpp"
#include "../../src/ui/views/memory/RegisterView.hpp"
#include "../../src/ui/views/mpi/ServerRackView.hpp"
#include "../../src/ui/views/editor/SourceCodeView.hpp"
#include "../../src/ui/widgets/mpi/DifferentialGrid.hpp"
#include "../../src/ui/widgets/explorer/InlineFindBar.hpp"
#include "../../src/core/hpc/system/LocalSlurmBackend.hpp"
#include "../../src/ui/widgets/console/HpcConsoleWidget.hpp"
#include "../../src/ui/widgets/explorer/SpackManager.hpp"
#include "../../src/ui/widgets/explorer/ProjectExplorerWidget.hpp"

/** @brief Tests side dock resizability limits and xref / decompiler integration. */
void TestMainWindowUI::testDockResizabilityAndXrefDecompiler() {
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(1440, 900); mainWindow.loadPreviewFixture(); mainWindow.show();
    QVERIFY(QTest::qWaitForWindowExposed(&mainWindow)); QApplication::processEvents();
    // 1. Left & Right Dock Resizability.
    QDockWidget* leftDock = nullptr; QDockWidget* rightDock = nullptr;
    for (QDockWidget* dock : mainWindow.findChildren<QDockWidget*>()) {
        const auto area = mainWindow.dockWidgetArea(dock);
        if (area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea) {
            QVERIFY2(dock->minimumWidth() <= 200 && dock->maximumWidth() >= 1000, qPrintable(dock->windowTitle()));
            if (dock->widget()) QVERIFY2(dock->widget()->minimumWidth() <= 200 && dock->widget()->maximumWidth() >= 1000, qPrintable(dock->windowTitle()));
            if (area == Qt::LeftDockWidgetArea && !leftDock) leftDock = dock;
            if (area == Qt::RightDockWidgetArea && dock->objectName() == QStringLiteral("RegisterViewDock")) rightDock = dock;
        }
    }
    QVERIFY(leftDock != nullptr && rightDock != nullptr);
    mainWindow.resizeDocks({leftDock}, {340}, Qt::Horizontal); mainWindow.resizeDocks({rightDock}, {420}, Qt::Horizontal);
    QApplication::processEvents();
    QVERIFY2(std::abs(leftDock->width() - 340) <= 30, qPrintable(QString("Left dock width %1 did not resize near 340").arg(leftDock->width())));
    QVERIFY2(std::abs(rightDock->width() - 420) <= 30, qPrintable(QString("Right dock width %1 did not resize near 420").arg(rightDock->width())));
    // 2. Xrefs & Decompiler Mode in DisassemblyView.
    auto* disassemblyView = mainWindow.disassemblyView(); QVERIFY(disassemblyView != nullptr);
    const QVector<uint64_t> xrefs = disassemblyView->xrefsToAddress(0x00401149ULL);
    QVERIFY2(xrefs.size() >= 2 && xrefs.contains(0x00401163ULL) && xrefs.contains(0x0040116eULL), qPrintable(QString("Expected >= 2 xrefs to 0x00401149, got %1").arg(xrefs.size())));
    const QString pseudocode = disassemblyView->decompiledPseudocode();
    QVERIFY(!pseudocode.isEmpty() && (pseudocode.contains("int main(") || pseudocode.contains("sym.main")) && pseudocode.contains("MPI_Init") && pseudocode.contains("401149"));
    disassemblyView->setDecompilerMode(true); QVERIFY(disassemblyView->isDecompilerMode());
    disassemblyView->setDecompilerMode(false); QVERIFY(!disassemblyView->isDecompilerMode());
}
/** @brief Tests memory view toolbar geometry and source file line length limits. */
void TestMainWindowUI::testMemViewToolbarNoTruncationAndDisassemblyLayout() {
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(1440, 900); mainWindow.show();
    QVERIFY(QTest::qWaitForWindowExposed(&mainWindow)); QApplication::processEvents();
    // 1. MemView toolbar button & input non-truncation + non-overlap check (HEX DUMP & LIBRARY MEMORY MAP).
    auto* memView = mainWindow.memView(); QVERIFY(memView != nullptr);
    if (auto* bottomTabs = mainWindow.findChild<QTabWidget*>("BottomConsoleTabs")) { bottomTabs->setCurrentWidget(memView); QApplication::processEvents(); }
    auto* hexBtn = memView->findChild<QPushButton*>("memHexModeBtn"); auto* mapBtn = memView->findChild<QPushButton*>("memMapModeBtn");
    auto* popBtn = memView->findChild<QPushButton*>("memPopOutBtn"); auto* badge = memView->findChild<QLabel*>("memSourceBadge");
    QVERIFY(hexBtn && mapBtn && popBtn && badge);
    auto checkNoOverlap = [&]() {
        const QList<QWidget*> w = {hexBtn, mapBtn, badge, popBtn};
        for (int i = 0; i < w.size(); ++i) for (int j = i + 1; j < w.size(); ++j) QVERIFY2(!w[i]->geometry().intersects(w[j]->geometry()), "MemView toolbar overlap");
    };
    const auto buttons = memView->findChildren<QPushButton*>(); QVERIFY(!buttons.isEmpty());
    for (QPushButton* btn : buttons) if (btn->isVisible()) QVERIFY(btn->width() >= btn->fontMetrics().horizontalAdvance(btn->text()) + 12);
    auto* addrInput = memView->findChild<QLineEdit*>(); QVERIFY(addrInput != nullptr && addrInput->width() >= 90); checkNoOverlap();
    // Switch to LIBRARY MEMORY MAP: hex-only controls hide, badge/buttons do not overlap, table sorts descending by RSS.
    mapBtn->click(); QApplication::processEvents(); checkNoOverlap(); QVERIFY(!addrInput->isVisible());
    memView->notifyRankStoppedOrSelected(0, QCoreApplication::applicationPid(), 1); QApplication::processEvents();
    QVERIFY2(badge->text().contains(QString::number(QCoreApplication::applicationPid())), qPrintable(badge->text()));
    if (auto* tbl = memView->findChild<QTableWidget*>("memoryBreakdownTable"); tbl && tbl->rowCount() >= 2) QVERIFY(tbl->item(0, 2)->text().toDouble() >= tbl->item(tbl->rowCount() - 1, 2)->text().toDouble());
    // Verify 5 Memory Map color schemes in #memProfileColorSchemeCombo and #memoryMapColorSchemeCombo.
    auto* schemeCombo = memView->findChild<QComboBox*>("memProfileColorSchemeCombo"); QVERIFY2(schemeCombo && schemeCombo->count() == 5, "MemoryProfilerWidget must expose 5-scheme #memProfileColorSchemeCombo");
    { gridlock::ui::PreferencesDialog pd(&mainWindow); auto* prefScheme = pd.findChild<QComboBox*>("memoryMapColorSchemeCombo"); QVERIFY2(prefScheme && prefScheme->count() == 5, "PreferencesDialog Appearance must expose #memoryMapColorSchemeCombo"); }
    // Verify switching schemes repaints #memoryTreemapCanvas and differentiates Heap / Call Site blocks.
    auto* treemap = memView->findChild<QWidget*>("memoryTreemapCanvas"); QVERIFY(treemap != nullptr); treemap->resize(640, 220);
    schemeCombo->setCurrentIndex(0); QApplication::processEvents(); const QImage imgDist = treemap->grab().toImage(); schemeCombo->setCurrentIndex(1); QApplication::processEvents(); const QImage imgVir = treemap->grab().toImage(); QVERIFY2(imgDist != imgVir, "Switching Memory Map color scheme must repaint treemap with distinct palette");
    // Confirm ConfigManager persistence and per-module color differentiation within Heap / Call Site.
    gridlock::core::ConfigManager::instance().setMemoryMapColorScheme(QStringLiteral("Distinct")); const gridlock::ui::MemoryProfileEntry h1{QStringLiteral("Process Heap"), QString(), QStringLiteral("Heap / Call Site"), QStringLiteral("[heap]"), 1024, 0, 0, 0, 0, 0, {}}, h2{QStringLiteral("libopenblas.so.0"), QString(), QStringLiteral("Heap / Call Site"), QStringLiteral("blas_memory_alloc"), 512, 0, 0, 0, 0, 0, {}}, h3{QStringLiteral("inspection_demo"), QString(), QStringLiteral("Heap / Call Site"), QStringLiteral("allocateHaloBuffers"), 256, 0, 0, 0, 0, 0, {}};
    const QColor c1 = gridlock::ui::MemoryProfilerWidget::colorForEntry(0, 3, h1, QStringLiteral("Distinct")), c2 = gridlock::ui::MemoryProfilerWidget::colorForEntry(1, 3, h2, QStringLiteral("Distinct")), c3 = gridlock::ui::MemoryProfilerWidget::colorForEntry(2, 3, h3, QStringLiteral("Distinct")); QVERIFY(c1 != c2 && c2 != c3 && c1 != c3);
    popBtn->click(); QApplication::processEvents(); QVERIFY(memView->isPoppedOut() && popBtn->window()->isWindow() && popBtn->window()->width() >= 1000 && popBtn->window()->height() >= 650);
    popBtn->click(); QApplication::processEvents(); QVERIFY(!memView->isPoppedOut()); hexBtn->click(); QApplication::processEvents(); QVERIFY(addrInput->isVisible());
    mainWindow.setWorkspacePerspective(QStringLiteral("Binary")); QApplication::processEvents();
    auto* disassemblyView = mainWindow.disassemblyView(); QVERIFY(disassemblyView != nullptr && disassemblyView->width() >= 420);
    for (QSplitter* sp : mainWindow.findChildren<QSplitter*>()) QVERIFY2(sp->opaqueResize(), "QSplitter must use opaqueResize(true) for Wayland");
    QTemporaryDir tmpSrcDir; QVERIFY(tmpSrcDir.isValid()); const QString cppPath = tmpSrcDir.filePath(QStringLiteral("exit_check.cpp")); { QFile f(cppPath); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("int main() { return 0; }\n"); }
    auto* mw = new gridlock::ui::MainWindow(); mw->resize(1024, 700); mw->show(); QApplication::processEvents(); if (auto* tabs = mw->findChild<gridlock::ui::EditorTabManager*>()) tabs->openFile(cppPath); if (auto* mv = mw->findChild<gridlock::ui::MemView*>()) mv->setPoppedOut(true); QApplication::processEvents(); QVERIFY(mw->close()); delete mw; gridlock::core::ClangdLspClient::instance().shutdown(); QVERIFY(!gridlock::core::ClangdLspClient::instance().isRunning());
}
/** @brief Tests preferred screen routing and offscreen startup configuration. */
void TestMainWindowUI::testOffscreenDefaultAndPreferredScreenRouting() {
    // Instantiate MainWindow and verify every dock owns its custom titleBarWidget safely.
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(); const auto docks = mainWindow.findChildren<QDockWidget*>(); QVERIFY(!docks.isEmpty());
    for (QDockWidget* dock : docks) if (dock && dock->titleBarWidget()) QVERIFY2(dock->titleBarWidget()->parentWidget() == dock && !dock->titleBarWidget()->isWindow(), qPrintable(QString("Dock '%1' titleBarWidget ownership").arg(dock->objectName())));
    // Confirm resolvePreferredScreen falls back to primaryScreen on empty or unknown monitor hints.
    QScreen* primary = QGuiApplication::primaryScreen(); QVERIFY(primary != nullptr);
    QCOMPARE(mainWindow.resolvePreferredScreen(""), primary); QCOMPARE(mainWindow.resolvePreferredScreen("nonexistent_monitor_xyz"), primary);
    mainWindow.applyPreferredScreenRouting("27", true); QVERIFY(mainWindow.testAttribute(Qt::WA_ShowWithoutActivating) && mainWindow.preferredMonitorHint() == QStringLiteral("27"));
    mainWindow.applyPreferredScreenRouting("2560x1440", false); QVERIFY(!mainWindow.testAttribute(Qt::WA_ShowWithoutActivating) && mainWindow.preferredMonitorHint() == QStringLiteral("2560x1440"));
    // Persist monitor preference and unfocused launch flag inside an isolated temporary config dir.
    auto& cfg = gridlock::core::ConfigManager::instance(); const QString prevMonitor = cfg.preferredMonitor(); const bool prevUnfocused = cfg.openUnfocused();
    QTemporaryDir tmpConfigDir; QVERIFY(tmpConfigDir.isValid());
    const QByteArray prevTestDir = qgetenv("GRIDLOCK_TEST_CONFIG_DIR"); qputenv("GRIDLOCK_TEST_CONFIG_DIR", tmpConfigDir.path().toUtf8()); cfg.loadConfig();
    cfg.setPreferredMonitor("2560x1440"); cfg.setOpenUnfocused(true); cfg.loadConfig(); QVERIFY(cfg.preferredMonitor() == QStringLiteral("2560x1440") && cfg.openUnfocused());
    cfg.setPreferredMonitor("1920x1080"); cfg.setOpenUnfocused(false); cfg.loadConfig(); QVERIFY(cfg.preferredMonitor() == QStringLiteral("1920x1080") && !cfg.openUnfocused());
    if (prevTestDir.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR"); else qputenv("GRIDLOCK_TEST_CONFIG_DIR", prevTestDir);
    cfg.loadConfig(); cfg.setPreferredMonitor(prevMonitor); cfg.setOpenUnfocused(prevUnfocused);
}

/** @brief Tests address history back/forward navigation, string lists, RegisterView filter/sort, and bookmarks. */
void TestMainWindowUI::testNavigationHistoryStringsAndBookmarks() {
    // Load synthetic preview fixture and grab disassembly, explorer, memory, and register widgets.
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(); mainWindow.loadPreviewFixture();
    auto* disassemblyView = mainWindow.disassemblyView(); auto* projectExplorer = mainWindow.projectExplorerWidget();
    auto* memView = mainWindow.memView(); auto* regView = mainWindow.findChild<gridlock::ui::RegisterView*>();
    QVERIFY(disassemblyView != nullptr && projectExplorer != nullptr && memView != nullptr && regView != nullptr);
    // Verify RegisterView #registerSearchEdit filtering, interactive headers, and column sorting.
    regView->seedPreviewRegisters();
    auto* regTable = regView->findChild<QTableWidget*>(QStringLiteral("cutterRegisterTable")); auto* regSearch = regView->findChild<QLineEdit*>(QStringLiteral("registerSearchEdit"));
    QVERIFY2(regTable && regSearch && regTable->isSortingEnabled() && regTable->horizontalHeader()->sectionResizeMode(0) == QHeaderView::Interactive, "RegisterView must expose #registerSearchEdit, sorting, and Interactive header");
    // Confirm filtering for "rsp" isolates 1 matching register row and clear() restores all rows.
    const int totalRegs = regTable->rowCount(); QVERIFY(totalRegs >= 10);
    auto visRegRows = [&]() { QStringList r; for (int i = 0; i < regTable->rowCount(); ++i) if (!regTable->isRowHidden(i)) r << regTable->item(i, 0)->text(); return r; };
    regSearch->setText(QStringLiteral("rsp")); QApplication::processEvents();
    QVERIFY2(visRegRows().contains(QStringLiteral("rsp")) && visRegRows().size() == 1, qPrintable(visRegRows().join(',')));
    regSearch->clear(); QApplication::processEvents(); QCOMPARE(visRegRows().size(), totalRegs);
    // Sort column 0 ascending vs descending and confirm first visible register flips cleanly.
    regTable->sortByColumn(0, Qt::AscendingOrder); QApplication::processEvents(); const QString asc0 = regTable->item(0, 0)->text();
    regTable->sortByColumn(0, Qt::DescendingOrder); QApplication::processEvents(); const QString desc0 = regTable->item(0, 0)->text();
    QVERIFY2(asc0 != desc0 && asc0 < desc0, "Sorting RegisterView NAME asc/desc must invert row order");
    // Seek across sequence of virtual addresses and verify back/forward navigation.
    QVERIFY(mainWindow.seekToAddressOrExpression("0x00401120")); QCOMPARE(disassemblyView->currentAddress(), 0x00401120ULL);
    QVERIFY(mainWindow.seekToAddressOrExpression("0x00401149")); QCOMPARE(disassemblyView->currentAddress(), 0x00401149ULL);
    QVERIFY(mainWindow.seekToAddressOrExpression("0x00401178")); QCOMPARE(disassemblyView->currentAddress(), 0x00401178ULL);
    QVERIFY(mainWindow.canNavigateBack() && !mainWindow.canNavigateForward());
    QVERIFY(mainWindow.navigateBack()); QCOMPARE(disassemblyView->currentAddress(), 0x00401149ULL);
    QVERIFY(mainWindow.canNavigateBack() && mainWindow.canNavigateForward());
    QVERIFY(mainWindow.navigateForward()); QCOMPARE(disassemblyView->currentAddress(), 0x00401178ULL);
    QVERIFY(!mainWindow.canNavigateForward());
    // Activate a binary string entry in Strings mode and confirm MemoryView follows target address.
    projectExplorer->setStringsMode(true); QVERIFY(projectExplorer->isStringsMode() && projectExplorer->stringCount() >= 4);
    QSignalSpy spyStr(projectExplorer, &gridlock::ui::ProjectExplorerWidget::symbolAddressSelected);
    QVERIFY(projectExplorer->activateString("MPI_COMM_WORLD") && spyStr.count() == 1);
    QCOMPARE(spyStr.at(0).at(0).toULongLong(), 0x00402000ULL); QCOMPARE(memView->currentBaseAddress(), 0x00402000ULL);
    QVERIFY(mainWindow.canNavigateBack());
    // Verify decompiler line <-> address bidirectional synchronization and token highlighting.
    disassemblyView->setSplitGraphDecompilerMode(true);
    QVERIFY(disassemblyView->seekToAddress(0x0040113dULL));
    const int initLine = disassemblyView->currentDecompilerLine();
    QVERIFY(initLine > 0 && disassemblyView->decompilerLineToAddress(initLine) == 0x0040113dULL);
    QCOMPARE(disassemblyView->addressToDecompilerLine(0x0040113dULL), initLine);
    const int loopLine = disassemblyView->addressToDecompilerLine(0x00401149ULL);
    QVERIFY(loopLine > 0 && disassemblyView->selectDecompilerLine(loopLine));
    QCOMPARE(disassemblyView->currentAddress(), 0x00401149ULL); QCOMPARE(memView->currentBaseAddress(), 0x00401149ULL);
    disassemblyView->highlightToken("argc"); QCOMPARE(disassemblyView->highlightedToken(), QStringLiteral("argc"));
    // Set address comments and toggle bookmarks.
    disassemblyView->setAddressComment(0x00401149ULL, " Outer loop rank check ");
    QCOMPARE(disassemblyView->addressComment(0x00401149ULL), QStringLiteral("Outer loop rank check"));
    QVERIFY(!disassemblyView->isBookmarked(0x00401149ULL) && disassemblyView->toggleBookmark(0x00401149ULL));
    QVERIFY(disassemblyView->isBookmarked(0x00401149ULL) && disassemblyView->bookmarkedAddresses().contains(0x00401149ULL));
    QVERIFY(!disassemblyView->toggleBookmark(0x00401149ULL) && !disassemblyView->isBookmarked(0x00401149ULL));
}

/** @brief Tests multi-language decompiler target generation and source fallback. */
void TestMainWindowUI::testCfgGraphDecompilerLanguagesAndSourceFallback() {
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(); mainWindow.loadPreviewFixture();
    auto* disassemblyView = mainWindow.disassemblyView(); QVERIFY(disassemblyView != nullptr);
    // Generate C target pseudocode and check typed locals, control flow, and MPI calls.
    disassemblyView->setDecompilerTargetLanguage("C"); QCOMPARE(disassemblyView->decompilerTargetLanguage(), QStringLiteral("C"));
    const QString cOut = disassemblyView->decompileToLanguage("C");
    QVERIFY((cOut.contains("int32_t") || cOut.contains("var_")) && (cOut.contains("if (") || cOut.contains("while (")) && cOut.contains("MPI_Init"));
    // Generate distinct C++ and high-level Pseudocode outputs for comparison.
    const QString cppOut = disassemblyView->decompileToLanguage("C++"); const QString pseudoOut = disassemblyView->decompileToLanguage("Pseudocode");
    QVERIFY(!cppOut.isEmpty() && !pseudoOut.isEmpty() && cppOut != cOut && pseudoOut != cOut && cppOut != pseudoOut);
    // Inspect resolved function signature header and verify basic-block CFG graph toggle.
    const QString sigHeader = disassemblyView->functionSignatureHeader();
    QVERIFY(!sigHeader.isEmpty() && sigHeader.contains("sym.main(int argc, char **argv)"));
    disassemblyView->setGraphMode(true); QVERIFY(disassemblyView->isGraphMode() && disassemblyView->basicBlockCount() >= 3);
    // Verify source code fallback engages on unmapped CRT/startup address misses.
    QVERIFY(mainWindow.seekToAddressOrExpression("0x00401120") && !mainWindow.isShowingDecompilerFallback());
    QVERIFY(mainWindow.seekToAddressOrExpression("0x00401000") && mainWindow.isShowingDecompilerFallback());
}

/**
 * @brief Tests CFG rank divergence badges, minimap overlay, and rack rank selection.
 */
void TestMainWindowUI::testCfgRankDivergenceMinimapAndRackSync() {
    // Instantiate primary MainWindow for rank telemetry sync tests.
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(1440, 900); mainWindow.loadPreviewFixture(); mainWindow.show();
    QVERIFY(QTest::qWaitForWindowExposed(&mainWindow));
    // Locate DisassemblyView, ServerRackView, and status bar telemetry pill.
    auto* disassemblyView = mainWindow.disassemblyView(); auto* serverRackView = mainWindow.serverRackView();
    auto* statusTelemetry = mainWindow.findChild<QLabel*>("cutterStatusTelemetry");
    QVERIFY(disassemblyView && serverRackView && statusTelemetry);

    // Set split graph decompiler and assign rank instruction pointers.
    disassemblyView->setSplitGraphDecompilerMode(true);
    // Populate 4 divergent rank program counters across distinct basic blocks.
    disassemblyView->setRankAddresses({{0, 0x00401168ULL}, {1, 0x00401155ULL}, {2, 0x00401157ULL}, {3, 0x0040115fULL}});
    // Verify Rank 0 maps to block 0x00401168, Rank 1 to 0x0040114f, Ranks 2 and 3 to 0x00401157.
    QCOMPARE(disassemblyView->ranksAtBlock(0x00401168ULL), QVector<int>{0});
    QCOMPARE(disassemblyView->ranksAtBlock(0x0040114fULL), QVector<int>{1});
    QCOMPARE(disassemblyView->ranksAtBlock(0x00401157ULL), (QVector<int>{2, 3}));

    // Verify minimap visibility toggle and geometry constraints.
    QVERIFY(disassemblyView->isGraphMinimapVisible() && disassemblyView->minimapRect().width() >= 80 && disassemblyView->minimapRect().height() >= 60);
    // Hide minimap overlay and confirm visibility flag flips false.
    disassemblyView->setGraphMinimapVisible(false);
    QVERIFY(!disassemblyView->isGraphMinimapVisible());
    // Re-enable minimap overlay and confirm visibility flag flips back to true.
    disassemblyView->setGraphMinimapVisible(true);
    QVERIFY(disassemblyView->isGraphMinimapVisible());

    // Select rank 1 in ServerRackView and verify status telemetry and address update.
    QVERIFY(serverRackView->selectRank(1) && serverRackView->selectedRank() == 1);
    // Confirm telemetry badge reports MPI RANK: 1 and DisassemblyView focuses 0x00401155.
    QVERIFY(statusTelemetry->text().contains("MPI RANK: 1") && disassemblyView->currentAddress() == 0x00401155ULL && disassemblyView->currentDecompilerLine() > 0);
}

/**
 * @brief Tests dynamic rank state updates without relying on constructor mocks.
 */
void TestMainWindowUI::testDynamicRankSyncWithoutHardcodedConstructorMocks() {
    // 1. Standalone widgets start clean with zero hardcoded mock ranks.
    gridlock::ui::ServerRackView standaloneRack; QCOMPARE(standaloneRack.rankNodeCount(), 0);
    gridlock::ui::DisassemblyView standaloneDisasm;
    QVERIFY(standaloneDisasm.ranksAtBlock(0x00401155ULL).isEmpty() && standaloneDisasm.ranksAtBlock(0x00401168ULL).isEmpty());

    // 2. Dynamic updateRanks(QList<RankState>) populates rank cards and PC addresses.
    QList<gridlock::RankState> states;
    for (int r = 0; r < 4; ++r) {
        gridlock::RankState st; st.rankId = r; st.currentState = "stopped";
        st.registers[16] = (r == 0) ? QStringLiteral("0x00401168") : QStringLiteral("0x00401155");
        states.append(st);
    }
    standaloneRack.updateRanks(states);
    QCOMPARE(standaloneRack.rankNodeCount(), 4); QCOMPARE(standaloneRack.rankPcAddress(0), 0x00401168ULL); QCOMPARE(standaloneRack.rankPcAddress(1), 0x00401155ULL);

    auto& mainWindow = gridlock::tests::acquireSharedMainWindow();
    auto* rack = mainWindow.serverRackView(); auto* disasm = mainWindow.serverRackView() ? mainWindow.disassemblyView() : nullptr;
    QVERIFY(rack && disasm); disasm->loadSampleDisassembly();
    rack->updateRanks(states); QCOMPARE(rack->rankNodeCount(), 4);
    QCOMPARE(disasm->ranksAtBlock(0x00401168ULL), QVector<int>{0}); QCOMPARE(disasm->ranksAtBlock(0x0040114fULL), (QVector<int>{1, 2, 3}));
    mainWindow.loadPreviewFixture(); QCOMPARE(rack->rankNodeCount(), 8);
    QCOMPARE(disasm->ranksAtBlock(0x00401120ULL), QVector<int>{0}); QCOMPARE(disasm->ranksAtBlock(0x00401157ULL), (QVector<int>{2, 3, 4, 5, 6, 7}));
}

void TestMainWindowUI::testElfBinaryInspectorAndStaticTargetLoad() {
    const QString smallBin = QFileInfo(QCoreApplication::applicationFilePath()).dir().filePath(QStringLiteral("gridlock_cliparser_tests"));
    const QString appPath = QFileInfo::exists(smallBin) ? smallBin : QCoreApplication::applicationFilePath(); QVERIFY(!appPath.isEmpty() && QFile::exists(appPath));
    gridlock::core::ElfBinaryInspector inspector; QVERIFY(inspector.loadFile(appPath) && inspector.isValid() && inspector.entryPoint() != 0ULL);
    const auto sections = inspector.sections(); QVERIFY(!sections.isEmpty());
    bool hasTextSection = false; uint64_t textVaddr = 0;
    for (const auto& sec : sections) if (sec.name == QStringLiteral(".text")) { hasTextSection = true; textVaddr = sec.address; break; }
    QVERIFY(hasTextSection && textVaddr != 0ULL && inspector.symbols().size() > 20 && inspector.strings().size() > 10);
    const QByteArray textBytes = inspector.readVirtualMemory(textVaddr, 32);
    QVERIFY(textBytes.size() == 32 && textBytes != QByteArray(32, '\0') && !inspector.disassembleRange(textVaddr, 32, QStringLiteral("entry")).isEmpty());
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(); QVERIFY(mainWindow.loadBinaryTarget(appPath));
    auto* explorer = mainWindow.findChild<gridlock::ui::ProjectExplorerWidget*>();
    QVERIFY(explorer != nullptr && explorer->symbolCount() > 20 && explorer->stringCount() > 10 && mainWindow.seekToAddressOrExpression(QString("0x%1").arg(textVaddr, 0, 16)));
    auto* memView = mainWindow.findChild<gridlock::ui::MemView*>(); auto* disasmView = mainWindow.findChild<gridlock::ui::DisassemblyView*>();
    QVERIFY(memView != nullptr && memView->currentBaseAddress() == textVaddr && disasmView != nullptr && !disasmView->toPlainText().isEmpty());
}

void TestMainWindowUI::testInteractiveXrefInspectorAndCallGraphSync() {
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(); mainWindow.loadPreviewFixture();
    auto* disasm = mainWindow.findChild<gridlock::ui::DisassemblyView*>(); QVERIFY(disasm != nullptr);
    const auto incoming = disasm->incomingXrefs(0x00401149ULL); QVERIFY(incoming.size() >= 2);
    bool foundBackEdge = false;
    for (const auto& xr : incoming) { QCOMPARE(xr.toAddress, 0x00401149ULL); if (xr.fromAddress == 0x00401163ULL || xr.fromAddress == 0x0040116eULL) foundBackEdge = true; QVERIFY(xr.type == QStringLiteral("JMP") || xr.type == QStringLiteral("CJMP")); }
    QVERIFY(foundBackEdge);
    const auto outgoing = disasm->outgoingXrefs(0x00401120ULL); QVERIFY(outgoing.size() >= 2);
    bool foundMpiInitCall = false, foundMpiFinalizeCall = false;
    for (const auto& xr : outgoing) { if (xr.type == QStringLiteral("CALL")) { if (xr.toAddress == 0x00401050ULL || xr.instructionText.contains(QStringLiteral("MPI_Init"))) foundMpiInitCall = true; if (xr.toAddress == 0x00401060ULL || xr.instructionText.contains(QStringLiteral("MPI_Finalize"))) foundMpiFinalizeCall = true; } }
    QVERIFY(foundMpiInitCall && foundMpiFinalizeCall);
    auto* dialog = disasm->openXrefInspector(0x00401149ULL);
    QVERIFY(dialog != nullptr && dialog->incomingRowCount() >= 2 && dialog->outgoingRowCount() >= 2 && !dialog->previewText().isEmpty());
    dialog->setFilterText(QStringLiteral("MPI_Init")); QVERIFY(dialog->outgoingRowCount() >= 1);
    dialog->setFilterText(QString()); QVERIFY(dialog->outgoingRowCount() >= 2);
    auto* memView = mainWindow.findChild<gridlock::ui::MemView*>();
    QVERIFY(memView != nullptr && dialog->activateIncomingXref(0));
    QCOMPARE(disasm->currentAddress(), incoming.first().fromAddress); QCOMPARE(memView->currentBaseAddress(), incoming.first().fromAddress);
}

void TestMainWindowUI::testPatchedElfExportWorkspaceSearchAndDeadlockPropagation() {
    const QString smallBin = QFileInfo(QCoreApplication::applicationFilePath()).dir().filePath(QStringLiteral("gridlock_cliparser_tests"));
    auto& mainWindow = gridlock::tests::acquireSharedMainWindow(); QVERIFY(mainWindow.loadBinaryTarget(QFileInfo::exists(smallBin) ? smallBin : QCoreApplication::applicationFilePath()));
    mainWindow.loadPreviewFixture();
    if (auto* terminalDock = mainWindow.findChild<gridlock::ui::TerminalDockWidget*>()) {
        terminalDock->setCustomFont("Cantarell", 11);
        QVERIFY(QFontInfo(terminalDock->activeTerminalFont()).fixedPitch());
    }
    auto* inspector = mainWindow.elfInspector(); QVERIFY(inspector != nullptr && inspector->isValid());
    uint64_t textAddr = 0;
    for (const auto& sec : inspector->sections()) if (sec.name == QStringLiteral(".text")) { textAddr = sec.address; break; }
    if (textAddr == 0) textAddr = inspector->entryPoint();
    QVERIFY(textAddr != 0);

    auto* memView = mainWindow.findChild<gridlock::ui::MemView*>();
    const QByteArray patchBytes = QByteArray::fromHex("9090");
    QSignalSpy patchSpy(memView, &gridlock::ui::MemView::bytesPatched);
    QVERIFY(memView != nullptr && memView->patchBytes(textAddr, patchBytes) && memView->patchedByteCount() == 2 && patchSpy.count() == 1);
    memView->revertAllPatches(); QCOMPARE(memView->patchedByteCount(), 0);
    QVERIFY(memView->patchBytes(textAddr, patchBytes));
    QTemporaryDir tempDir; const QString exportPath = tempDir.filePath(QStringLiteral("patched_gridlock_bin"));
    QVERIFY(tempDir.isValid() && mainWindow.exportPatchedBinary(exportPath) && QFile::exists(exportPath));
    gridlock::core::ElfBinaryInspector verifyInspector(exportPath);
    QVERIFY(verifyInspector.isValid() && verifyInspector.readVirtualMemory(textAddr, 2) == patchBytes && verifyInspector.writeVirtualMemory(textAddr, patchBytes));

    auto* disasm = mainWindow.findChild<gridlock::ui::DisassemblyView*>(); QVERIFY(disasm != nullptr);
    const int initialArcs = disasm->branchArcCount();
    QVERIFY(disasm->patchInstruction(0x00401155ULL, QStringLiteral("nop")) && disasm->patchedInstructionCount() == 1 && disasm->branchArcCount() == initialArcs - 1);
    const auto searchMatches = mainWindow.searchWorkspace(QStringLiteral("main"));
    bool foundValidAddress = false;
    for (const auto& match : searchMatches) {
        if (match.address != 0 && (match.label.contains(QStringLiteral("main"), Qt::CaseInsensitive) || match.contextSnippet.contains(QStringLiteral("main"), Qt::CaseInsensitive))) { foundValidAddress = true; break; }
    }
    QVERIFY(!searchMatches.isEmpty() && foundValidAddress);
    const QVector<int> detectedCycle = mainWindow.detectAndHighlightDeadlock({{0, 1}, {1, 0}});
    auto* telemetryLabel = mainWindow.findChild<QLabel*>(QStringLiteral("cutterStatusTelemetry"));
    QVERIFY(detectedCycle.contains(0) && detectedCycle.contains(1) && disasm->deadlockCycleRanks().contains(0) && telemetryLabel && telemetryLabel->text().contains(QStringLiteral("DEADLOCK")));
}

void TestMainWindowUI::testMultiDistroPackageManagerParsingAndViewModes() {
    gridlock::ui::HpcConsoleWidget widget; QVERIFY(!widget.activePackageManagerBackend().isEmpty());
    const QString pacmanOut = QStringLiteral("extra/openmpi 5.0.5-1 [installed]\n    High performance message passing library (MPI)\nextra/fftw 3.3.10-7\n    Library for computing the discrete Fourier transform\n");
    const auto pacmanRecs = widget.parsePackageManagerOutput(QStringLiteral("pacman"), pacmanOut);
    QVERIFY(pacmanRecs.size() == 2 && pacmanRecs[0].name == QStringLiteral("openmpi") && pacmanRecs[0].version == QStringLiteral("5.0.5-1") && pacmanRecs[0].repository == QStringLiteral("extra") && pacmanRecs[0].status == QStringLiteral("Installed") && pacmanRecs[1].name == QStringLiteral("fftw") && pacmanRecs[1].status == QStringLiteral("Available"));
    const auto dnfRecs = widget.parsePackageManagerOutput(QStringLiteral("dnf"), QStringLiteral("Last metadata expiration check...\n=== Name & Summary Matched: openmpi ===\nopenmpi.x86_64 : Open Message Passing Interface\nopenmpi-devel.x86_64 : Development headers for OpenMPI\n"));
    const auto dnf5Recs = widget.parsePackageManagerOutput(QStringLiteral("dnf"), QStringLiteral("Updating and loading repositories:\nRepositories loaded.\nMatched fields: name, summary\n fd-find.x86_64\tFast and user-friendly alternative to find\n fdupes.x86_64  Finds duplicate files in a given set of directories\n"));
    QVERIFY(dnfRecs.size() == 2 && dnfRecs[0].name == QStringLiteral("openmpi") && dnf5Recs.size() == 2 && dnf5Recs[0].name == QStringLiteral("fd-find") && dnf5Recs[0].arch == QStringLiteral("x86_64") && dnf5Recs[1].name == QStringLiteral("fdupes"));
    const auto aptRecs = widget.parsePackageManagerOutput(QStringLiteral("apt"), QStringLiteral("openmpi-bin - high performance message passing library -- binaries\nlibopenmpi-dev - high performance message passing library -- header files\n"));
    const auto zypperRecs = widget.parsePackageManagerOutput(QStringLiteral("zypper"), QStringLiteral("S  | Name        | Type    | Version   | Arch   | Repository\n---+-------------+---------+-----------+--------+----------------\ni+ | openmpi4    | package | 4.1.6-1.1 | x86_64 | Main Repository\n   | openmpi4-devel | package | 4.1.6-1.1 | x86_64 | Main Repository\n"));
    QVERIFY(aptRecs.size() == 2 && aptRecs[0].name == QStringLiteral("openmpi-bin") && zypperRecs.size() == 2 && zypperRecs[0].name == QStringLiteral("openmpi4") && zypperRecs[0].status == QStringLiteral("Installed") && zypperRecs[1].status == QStringLiteral("Available"));
    widget.displayPackageRecords(pacmanRecs, pacmanOut); QCOMPARE(widget.packageTableRowCount(), 2);
    for (const QString& mode : {QStringLiteral("Table"), QStringLiteral("List"), QStringLiteral("Raw")}) { widget.setViewMode(mode); QCOMPARE(widget.currentViewMode(), mode); }
    auto* listBrowser = widget.findChild<QTextBrowser*>(); QVERIFY(listBrowser != nullptr && listBrowser->toPlainText().contains(QStringLiteral("openmpi")));
    auto* statusCombo = widget.findChild<QComboBox*>(QStringLiteral("packageStatusFilterCombo"));
    QVERIFY(statusCombo != nullptr && statusCombo->minimumWidth() >= 145 && statusCombo->count() == 3 && !statusCombo->itemIcon(0).isNull());
    const int fdMatches = widget.searchPackagesSynchronously(QStringLiteral("fd"), 5000);
    QVERIFY2(fdMatches > 0 && widget.visiblePackageCount() == fdMatches, "Live host package query for 'fd' must return > 0 real system/repo packages");
}

void TestMainWindowUI::testProjectExplorerFileCrudAndBuildRegistration() {
    QTemporaryDir tempDir; QVERIFY(tempDir.isValid());
    gridlock::ui::ProjectExplorerWidget explorer; explorer.setRootPath(tempDir.path());
    QVERIFY2(!explorer.isSymbolsMode() && !explorer.isStringsMode() && explorer.symbolCount() == 0 && explorer.stringCount() == 0, "ProjectExplorerWidget must start in FILES mode with 0 symbols and 0 strings");
    gridlock::ui::DisassemblyView idleDisasm;
    QVERIFY2(idleDisasm.basicBlockCount() == 0 && idleDisasm.decompiledPseudocode().isEmpty() && !idleDisasm.toPlainText().contains(QStringLiteral("0x00401120")) && !idleDisasm.decompiledPseudocode().contains(QStringLiteral("var_4h")), "DisassemblyView must start empty");
    int createdCount = 0, renamedCount = 0, deletedCount = 0;
    QObject::connect(&explorer, &gridlock::ui::ProjectExplorerWidget::fileCreated, [&](const QString&) { ++createdCount; }); QObject::connect(&explorer, &gridlock::ui::ProjectExplorerWidget::fileRenamed, [&](const QString&, const QString&) { ++renamedCount; }); QObject::connect(&explorer, &gridlock::ui::ProjectExplorerWidget::fileDeleted, [&](const QString&) { ++deletedCount; });
    const QString cppPath = tempDir.filePath(QStringLiteral("solver_kernel.cpp")), hppPath = tempDir.filePath(QStringLiteral("solver_kernel.hpp"));
    QVERIFY2(explorer.createNewFile(tempDir.path(), QStringLiteral("solver_kernel.cpp")) && QFileInfo::exists(cppPath) && createdCount == 1 && explorer.createNewFile(tempDir.path(), QStringLiteral("solver_kernel.hpp")) && QFileInfo::exists(hppPath) && createdCount == 2, "createNewFile(.cpp/.hpp)");
    QFile hppFile(hppPath); QVERIFY(hppFile.open(QIODevice::ReadOnly) && QString::fromUtf8(hppFile.readAll()).contains(QStringLiteral("#pragma once")));
    QVERIFY2(explorer.createNewFolder(tempDir.path(), QStringLiteral("kernels")) && QDir(tempDir.filePath(QStringLiteral("kernels"))).exists(), "createNewFolder");
    auto* expFilter = explorer.findChild<QLineEdit*>(QStringLiteral("explorerFilterEdit")); auto* fsTree = explorer.findChild<QTreeView*>();
    auto* symTable = explorer.findChild<QTableWidget*>(QStringLiteral("symbolsTable")); auto* strTable = explorer.findChild<QTableWidget*>(QStringLiteral("stringsTable"));
    QVERIFY2(expFilter && expFilter->isClearButtonEnabled() && symTable && strTable && fsTree && symTable->isSortingEnabled() && strTable->isSortingEnabled() && symTable->horizontalHeader()->sectionResizeMode(0) == QHeaderView::Interactive && strTable->horizontalHeader()->sectionResizeMode(0) == QHeaderView::Interactive, "ProjectExplorerWidget headers");
    explorer.setSymbols({{QStringLiteral("z_func"), 0x401200ULL, 32}, {QStringLiteral("MPI_Init"), 0x401050ULL, 16}, {QStringLiteral("MPI_Barrier"), 0x401100ULL, 24}, {QStringLiteral("a_func"), 0x401010ULL, 8}});
    explorer.setStrings({{0x402050ULL, QStringLiteral(".rodata"), QStringLiteral("zebra_msg")}, {0x402000ULL, QStringLiteral(".rodata"), QStringLiteral("MPI_COMM_WORLD")}, {0x402010ULL, QStringLiteral(".dynstr"), QStringLiteral("alpha_str")}});
    auto visibleTreeNames = [&]() { QStringList out; const QModelIndex r = fsTree->rootIndex(); for (int i = 0; i < fsTree->model()->rowCount(r); ++i) out << fsTree->model()->index(i, 0, r).data().toString(); return out; };
    QTRY_VERIFY_WITH_TIMEOUT(visibleTreeNames().contains(QStringLiteral("solver_kernel.cpp")) && visibleTreeNames().contains(QStringLiteral("solver_kernel.hpp")), 3000);
    expFilter->setText(QStringLiteral("solver_kernel.hpp")); QApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(visibleTreeNames().contains(QStringLiteral("solver_kernel.hpp")) && !visibleTreeNames().contains(QStringLiteral("solver_kernel.cpp")), 3000);
    expFilter->clear(); QApplication::processEvents();
    QTRY_VERIFY_WITH_TIMEOUT(visibleTreeNames().contains(QStringLiteral("solver_kernel.cpp")), 3000);
    explorer.setSymbolsMode(true); QSignalSpy symClickSpy(&explorer, &gridlock::ui::ProjectExplorerWidget::symbolAddressSelected);
    expFilter->setText(QStringLiteral("MPI_")); QApplication::processEvents();
    QVERIFY2(symTable->rowCount() == 2 && symTable->item(0, 0)->text().startsWith(QStringLiteral("MPI_")) && symTable->item(1, 0)->text().startsWith(QStringLiteral("MPI_")), "SYMBOLS filter must keep only MPI_ rows");
    expFilter->clear(); QApplication::processEvents(); QCOMPARE(symTable->rowCount(), 4);
    symTable->sortByColumn(0, Qt::DescendingOrder); QApplication::processEvents(); QCOMPARE(symTable->item(0, 0)->text(), QStringLiteral("z_func"));
    emit symTable->cellActivated(0, 0); QCOMPARE(symClickSpy.count(), 1); QCOMPARE(symClickSpy.last().at(0).toULongLong(), 0x401200ULL);
    symTable->sortByColumn(1, Qt::AscendingOrder); QApplication::processEvents(); QCOMPARE(symTable->item(0, 0)->text(), QStringLiteral("a_func"));
    explorer.setStringsMode(true); expFilter->setText(QStringLiteral("MPI_COMM")); QApplication::processEvents();
    QVERIFY2(strTable->rowCount() == 1 && strTable->item(0, 2)->text() == QStringLiteral("MPI_COMM_WORLD"), "STRINGS filter must isolate MPI_COMM_WORLD");
    expFilter->clear(); QApplication::processEvents(); QCOMPARE(strTable->rowCount(), 3);
    strTable->sortByColumn(2, Qt::AscendingOrder); QApplication::processEvents(); QCOMPARE(strTable->item(0, 2)->text(), QStringLiteral("alpha_str"));
    explorer.setSymbolsMode(false);
    const QString renamedPath = tempDir.filePath(QStringLiteral("mpi_solver_kernel.cpp")), mesonBuildPath = tempDir.filePath(QStringLiteral("meson.build"));
    QVERIFY2(explorer.renameEntry(cppPath, QStringLiteral("mpi_solver_kernel.cpp")) && !QFileInfo::exists(cppPath) && QFileInfo::exists(renamedPath) && renamedCount == 1, "renameEntry");
    { QFile mf(mesonBuildPath); QVERIFY(mf.open(QIODevice::WriteOnly)); mf.write("executable('demo',\n  'src/main.cpp'\n)\n"); }
    QVERIFY2(explorer.registerSourceInBuildFile(mesonBuildPath, QStringLiteral("src/mpi_solver_kernel.cpp")), "registerSourceInBuildFile");
    QFile mfCheck(mesonBuildPath); QVERIFY(mfCheck.open(QIODevice::ReadOnly) && QString::fromUtf8(mfCheck.readAll()).contains(QStringLiteral("src/mpi_solver_kernel.cpp")));
    QVERIFY2(explorer.deleteEntry(renamedPath) && !QFileInfo::exists(renamedPath) && deletedCount == 1, "deleteEntry");

    const QString savedRepoRoot = QFileInfo::exists(QStringLiteral("meson.build")) ? QDir::currentPath() : QDir(QStringLiteral("..")).absolutePath();
    QTemporaryDir extDir, otherDir, unbuiltDir; QVERIFY(extDir.isValid() && otherDir.isValid() && unbuiltDir.isValid());
    for (const QString& sub : {QStringLiteral("SolverUtils"), QStringLiteral("ProblemSetup"), QStringLiteral("build_meson/meson-private"), QStringLiteral("src"), QStringLiteral(".gridlock")}) QVERIFY(QDir(extDir.path()).mkpath(sub));
    QVERIFY(QDir(otherDir.path()).mkpath(QStringLiteral("AMR_Electrode_Cut")) && QDir(unbuiltDir.path()).mkpath(QStringLiteral("src")));
    { QFile cm(extDir.filePath(QStringLiteral("CMakeLists.txt"))); QVERIFY(cm.open(QIODevice::WriteOnly)); cm.write("cmake_minimum_required(VERSION 3.20)\nproject(SolverDemo CXX)\n"); }
    const QString mainCpp = extDir.filePath(QStringLiteral("src/solver_main.cpp")), elfBin = extDir.filePath(QStringLiteral("build_meson/solver_demo"));
    { QFile sf(mainCpp); QVERIFY(sf.open(QIODevice::WriteOnly)); sf.write("#include <stdio.h>\nint main(int argc, char** argv) { (void)argc; (void)argv; puts(\"SOLVER_OUT_READY\"); fflush(stdout); return 0; }\n"); }
    { QFile uf1(unbuiltDir.filePath(QStringLiteral("CMakeLists.txt"))); QVERIFY(uf1.open(QIODevice::WriteOnly)); uf1.write("cmake_minimum_required(VERSION 3.20)\nproject(UnbuiltApp CXX)\n"); QFile uf2(unbuiltDir.filePath(QStringLiteral("src/main.cpp"))); QVERIFY(uf2.open(QIODevice::WriteOnly)); uf2.write("int main() { return 0; }\n"); }
    { QProcess cc; cc.start(QStringLiteral("g++"), {QStringLiteral("-g"), QStringLiteral("-O0"), mainCpp, QStringLiteral("-o"), elfBin}); QVERIFY2(cc.waitForFinished(10000) && cc.exitCode() == 0 && QFileInfo::exists(elfBin), "g++ must compile build_meson/solver_demo"); }
    QFile::copy(elfBin, extDir.filePath(QStringLiteral("build_meson/meson-private/sanitycheckcpp.exe")));
    auto& mw = gridlock::tests::acquireSharedMainWindow(1440, 900); mw.show(); QCoreApplication::processEvents();
    const bool switchedViaMw = mw.switchWorkspaceDirectory(extDir.path());
    auto* pe = mw.projectExplorerWidget(); auto* tree = pe ? pe->findChild<QTreeView*>() : nullptr; auto* targetCombo = mw.findChild<QComboBox*>(QStringLiteral("toolbarTargetSelector")); auto* rankSpin = mw.findChild<QSpinBox*>(QStringLiteral("toolbarRankSpin")); auto* termDock = mw.findChild<gridlock::ui::TerminalDockWidget*>();
    QVERIFY(pe != nullptr && tree != nullptr && tree->model() != nullptr && targetCombo != nullptr && rankSpin != nullptr && termDock != nullptr);
    QVERIFY2(switchedViaMw && !pe->isSymbolsMode() && !pe->isStringsMode(), "Opening external workspace must switch ProjectExplorerWidget to FILES mode via switchWorkspaceDirectory");
    QCOMPARE(termDock->workingDirectory(), QFileInfo(extDir.path()).canonicalFilePath());
    QTRY_VERIFY_WITH_TIMEOUT(tree->model()->rowCount(tree->rootIndex()) >= 4, 3000);
    auto visibleEntries = [&]() { QStringList out; const QModelIndex r = tree->rootIndex(); for (int i = 0; i < tree->model()->rowCount(r); ++i) out << tree->model()->index(i, 0, r).data().toString(); return out; };
    const QStringList extEntries = visibleEntries();
    QVERIFY2(extEntries.contains(QStringLiteral("SolverUtils")) && extEntries.contains(QStringLiteral("ProblemSetup")) && extEntries.contains(QStringLiteral("build_meson")) && !extEntries.contains(QStringLiteral("agent.md")) && !extEntries.contains(QStringLiteral("sonar-project.properties")), qPrintable(extEntries.join(QLatin1Char(','))));
    QVERIFY2(targetCombo->currentText().contains(QStringLiteral("solver_demo")) && !targetCombo->currentText().contains(QStringLiteral("inspection_demo")) && targetCombo->findText(QStringLiteral("sanitycheckcpp"), Qt::MatchContains) < 0, qPrintable(targetCombo->currentText()));
    pe->setRootPath(otherDir.path()); QTRY_VERIFY_WITH_TIMEOUT(visibleEntries().contains(QStringLiteral("AMR_Electrode_Cut")), 3000);
    QVERIFY2(!visibleEntries().contains(QStringLiteral("SolverUtils")) && mw.windowTitle().contains(QFileInfo(otherDir.path()).fileName()), "ProjectExplorer setRootPath must sync MainWindow");
    const QString wsToml = extDir.filePath(QStringLiteral(".gridlock/workspace.toml"));
    { QFile tf(wsToml); QVERIFY(tf.open(QIODevice::WriteOnly)); tf.write("[workspace]\nwatched_variables = []\nactive_breakpoints = []\nselected_ranks = [0]\n"); }
    QVERIFY(gridlock::core::managers::SessionManager::instance().loadSession(wsToml).has_value());
    auto* fsModel = qobject_cast<QFileSystemModel*>(tree->model());
    QTRY_VERIFY_WITH_TIMEOUT(fsModel && QFileInfo(fsModel->filePath(tree->rootIndex())).canonicalFilePath() == QFileInfo(extDir.path()).canonicalFilePath() && visibleEntries().contains(QStringLiteral("SolverUtils")), 3000);
    QVERIFY2(targetCombo->currentText().contains(QStringLiteral("solver_demo")), "SessionManager loadSession(.gridlock/workspace.toml) must restore workspace target");
    const QString extCanon = QFileInfo(extDir.path()).canonicalFilePath(), altBin = extDir.filePath(QStringLiteral("build_meson/alt_solver"));
    QFile::copy(elfBin, altBin); auto& cfg = gridlock::core::ConfigManager::instance(); const auto origDs = cfg.debuggerSettings();
    gridlock::ui::ProjectSettingsDialog psDlg(&mw);
    auto* tbCombo = psDlg.findChild<QComboBox*>(QStringLiteral("targetBinaryCombo")); auto* tbBrowse = psDlg.findChild<QPushButton*>(QStringLiteral("targetBrowseBtn")); auto* argsEd = psDlg.findChild<QLineEdit*>(QStringLiteral("targetArgsEdit")); auto* wdEd = psDlg.findChild<QLineEdit*>(QStringLiteral("workingDirEdit")); auto* wdBrowse = psDlg.findChild<QPushButton*>(QStringLiteral("workingDirBrowseBtn")); auto* ranksSp = psDlg.findChild<QSpinBox*>(QStringLiteral("mpiRanksSpin")); auto* mpiArgsEd = psDlg.findChild<QLineEdit*>(QStringLiteral("mpiArgsEdit"));
    QVERIFY2(tbCombo && tbCombo->isEditable() && tbBrowse && argsEd && wdEd && wdBrowse && ranksSp && mpiArgsEd, "ProjectSettingsDialog missing controls");
    QVERIFY2(tbCombo->currentText().contains(QStringLiteral("solver_demo")) && QFileInfo(wdEd->text()).canonicalFilePath() == extCanon, qPrintable(tbCombo->currentText() + QLatin1Char('|') + wdEd->text()));
    tbCombo->setCurrentText(altBin); argsEd->setText(QStringLiteral("config_28A.toml --verbose")); wdEd->setText(extCanon); ranksSp->setValue(6); mpiArgsEd->setText(QStringLiteral("--oversubscribe --bind-to core")); psDlg.accept(); QApplication::processEvents();
    const auto ps = cfg.projectSettings();
    const bool persistedOk = QFileInfo(QString::fromStdString(ps.targetBinary)).canonicalFilePath() == QFileInfo(altBin).canonicalFilePath() && ps.targetArguments == QStringLiteral("config_28A.toml --verbose") && QFileInfo(QString::fromStdString(ps.workingDirectory)).canonicalFilePath() == extCanon && ps.mpiRanks == 6 && ps.mpiArgs == QStringLiteral("--oversubscribe --bind-to core");
    QVERIFY2(persistedOk && targetCombo->currentText().contains(QStringLiteral("alt_solver")) && rankSpin->value() == 6, "Saving ProjectSettingsDialog must persist settings and sync MainWindow TARGET/RANKS");
    QFileDialog fd(&mw); fd.setOption(QFileDialog::DontUseNativeDialog, true); const QUrl ghostUrl = QUrl::fromLocalFile(QStringLiteral("/home/nonexistent_ghost_user_9999"));
    fd.setSidebarUrls({ghostUrl}); fd.open(); QApplication::processEvents(); fd.hide(); auto* fdTree = fd.findChild<QTreeView*>();
    QVERIFY2(QFileInfo(fd.directory().absolutePath()).canonicalFilePath() == extCanon && !fd.sidebarUrls().contains(ghostUrl) && fd.sidebarUrls().contains(QUrl::fromLocalFile(extCanon)) && fd.width() >= 880 && fdTree && fdTree->header() && fdTree->header()->sectionSize(0) >= 300, "QFileDialog must default to active workspace, prune ghost bookmarks, and prevent column clipping");
    const QString customWd = QFileInfo(extDir.filePath(QStringLiteral("build_meson"))).canonicalFilePath();
    gridlock::ui::ProjectSettingsDialog psDlg2(&mw);
    auto* wdEd2 = psDlg2.findChild<QLineEdit*>(QStringLiteral("workingDirEdit")); QVERIFY(wdEd2 != nullptr);
    psDlg2.show(); QApplication::processEvents(); wdEd2->setText(customWd); psDlg2.accept(); QApplication::processEvents();
    QCOMPARE(termDock->workingDirectory(), customWd); termDock->ensureShellStarted(); QTRY_VERIFY_WITH_TIMEOUT(termDock->shellPid() > 0, 1500);
    const QString pwdFile = QDir(customWd).filePath(QStringLiteral(".pwd_check")); termDock->sendCommand(QStringLiteral("pwd > .pwd_check"));
    for (int attempt = 0; attempt < 3 && !QTest::qWaitFor([&]() { return QFileInfo::exists(pwdFile); }, 350); ++attempt) termDock->sendCommand(QStringLiteral("pwd > .pwd_check"));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(pwdFile), 10000);
    { QFile pf(pwdFile); QVERIFY(pf.open(QIODevice::ReadOnly)); QCOMPARE(QString::fromUtf8(pf.readAll()).trimmed(), customWd); }
    auto* saveSessAct = mw.findChild<QAction*>(QStringLiteral("actionSaveSession")); QVERIFY2(saveSessAct != nullptr, "File menu must expose actionSaveSession");
    { auto ps = cfg.projectSettings(); ps.targetBinary = elfBin.toStdString(); ps.targetArguments = QStringLiteral("HEX"); ps.mpiRanks = 2; ps.workingDirectory = customWd.toStdString(); cfg.saveProjectSettings(ps); }
    QFile::remove(wsToml); saveSessAct->trigger(); QApplication::processEvents();
    QVERIFY2(QFileInfo::exists(wsToml) && QFileInfo::exists(extDir.filePath(QStringLiteral(".gridlock/settings.toml"))), "actionSaveSession must persist workspace.toml and settings.toml");
    auto* launchCmdEd = mw.findChild<QLineEdit*>(QStringLiteral("programLaunchCommandEdit")); auto* progOutView = mw.findChild<QPlainTextEdit*>(QStringLiteral("programOutputView"));
    QVERIFY2(launchCmdEd && launchCmdEd->isReadOnly() && progOutView && progOutView->isReadOnly(), "PROGRAM OUTPUT dock must expose read-only #programLaunchCommandEdit and #programOutputView");
    mw.syncCoordinatorWithConfig(); mw.startTargetWorkflow(); QApplication::processEvents();
    const QString launchTxt = launchCmdEd->text();
    QVERIFY2(launchTxt.contains(customWd) && (launchTxt.contains(QStringLiteral("mpirun")) || launchTxt.contains(QStringLiteral("mpiexec"))) && launchTxt.contains(QStringLiteral("-np")) && (launchTxt.contains(QStringLiteral("alt_solver")) || launchTxt.contains(QStringLiteral("solver_demo"))) && launchTxt.contains(QStringLiteral("HEX")), qPrintable(launchTxt));
    QTRY_VERIFY_WITH_TIMEOUT(progOutView->toPlainText().contains(QStringLiteral("SOLVER_OUT_READY")), 6000);
    QVERIFY2(!progOutView->toPlainText().contains(QStringLiteral("=thread-created")) && !progOutView->toPlainText().contains(QStringLiteral("*running,thread-id=")), qPrintable(progOutView->toPlainText()));
    mw.stopTargetWorkflow(); QApplication::processEvents();
    auto flushOut = [&]() { if (mw.metaObject()->indexOfMethod("flushProgramOutputBatch()") >= 0) QMetaObject::invokeMethod(&mw, "flushProgramOutputBatch"); else QCoreApplication::processEvents(); };
    QVERIFY2(!progOutView->isUndoRedoEnabled() && progOutView->wordWrapMode() == QTextOption::NoWrap, "#programOutputView undo/wrap policy");
    if (auto* clearOutBtn = progOutView->parentWidget() ? progOutView->parentWidget()->findChildren<QPushButton*>().value(1, nullptr) : nullptr) clearOutBtn->click();
    progOutView->resize(640, 180); progOutView->show(); QApplication::processEvents();
    auto* coord = mw.coordinator(); QVERIFY(coord != nullptr);
    QElapsedTimer burstTimer; burstTimer.start();
    for (int i = 0; i < 800; ++i) emit coord->programOutputReceived(i % 8, QStringLiteral("SolveSystem: GMRES iter %1 res=1e-6").arg(i), false);
    flushOut();
    const qint64 burstMs = burstTimer.elapsed();
    QVERIFY2(burstMs < 45 && progOutView->toPlainText().contains(QStringLiteral("GMRES iter 799")), qPrintable(QStringLiteral("800-line burst took %1ms").arg(burstMs)));
    QScrollBar* outSb = progOutView->verticalScrollBar(); QVERIFY(outSb != nullptr && outSb->maximum() > 0);
    outSb->setValue(0); QApplication::processEvents(); QCOMPARE(outSb->value(), 0);
    for (int i = 0; i < 20; ++i) emit coord->programOutputReceived(i % 8, QStringLiteral("TailLine %1").arg(i), false);
    flushOut(); QApplication::processEvents(); QCOMPARE(outSb->value(), 0);
    outSb->setValue(outSb->maximum()); QApplication::processEvents();
    for (int i = 0; i < 10; ++i) emit coord->programOutputReceived(i % 8, QStringLiteral("PinnedLine %1").arg(i), false);
    flushOut(); QApplication::processEvents(); QCOMPARE(outSb->value(), outSb->maximum());
    {
        QTemporaryDir xdgDir, wsA, wsB; QVERIFY(xdgDir.isValid() && wsA.isValid() && wsB.isValid());
        struct XdgGuard { QByteArray x = qgetenv("XDG_CONFIG_HOME"), t = qgetenv("GRIDLOCK_TEST_CONFIG_DIR"); gridlock::core::ConfigManager* c; bool tm = QStandardPaths::isTestModeEnabled();
            ~XdgGuard() { QStandardPaths::setTestModeEnabled(tm); if (x.isEmpty()) qunsetenv("XDG_CONFIG_HOME"); else qputenv("XDG_CONFIG_HOME", x); if (t.isEmpty()) qunsetenv("GRIDLOCK_TEST_CONFIG_DIR"); else qputenv("GRIDLOCK_TEST_CONFIG_DIR", t); c->loadConfig(); }
        } xdgGuard{qgetenv("XDG_CONFIG_HOME"), qgetenv("GRIDLOCK_TEST_CONFIG_DIR"), &cfg, QStandardPaths::isTestModeEnabled()};
        QStandardPaths::setTestModeEnabled(false); qunsetenv("GRIDLOCK_TEST_CONFIG_DIR"); qputenv("XDG_CONFIG_HOME", xdgDir.path().toUtf8());
        cfg.loadConfig(); cfg.setThemeName(QStringLiteral("gridlock_slate"));
        const QString expectedToml = QDir(xdgDir.path()).filePath(QStringLiteral("gridlock/config.toml"));
        QCOMPARE(QFileInfo(cfg.configFilePath()).absoluteFilePath(), QFileInfo(expectedToml).absoluteFilePath());
        QVERIFY2(QFileInfo::exists(expectedToml) && !QDir(xdgDir.path()).exists(QStringLiteral("GridLock")) && !QFileInfo::exists(QDir(xdgDir.path()).filePath(QStringLiteral("gridlock/gridlock/config.toml"))), "Config path check");
        QDir(wsA.path()).mkpath("src"); QDir(wsB.path()).mkpath("src");
        const QString cA = QFileInfo(wsA.path()).canonicalFilePath(), cB = QFileInfo(wsB.path()).canonicalFilePath();
        QVERIFY2(mw.switchWorkspaceDirectory(wsA.path()), "wsA switch failed"); saveSessAct->trigger(); QApplication::processEvents(); QVERIFY2(mw.switchWorkspaceDirectory(wsB.path()), "wsB switch failed");
        auto* rm = mw.findChild<QMenu*>(QStringLiteral("menuRecentSessions")); QVERIFY2(rm != nullptr, "#menuRecentSessions missing");
        emit rm->aboutToShow(); QApplication::processEvents(); QAction* actA = nullptr; int iA = -1, iB = -1; bool hasClr = false;
        for (int i = 0; i < rm->actions().size(); ++i) { QAction* a = rm->actions().at(i); const QString d = a->data().toString();
            if (d.contains(cB) && iB < 0) iB = i; else if (d.contains(cA) && !actA) { iA = i; actA = a; }
            if (a->text().contains(QStringLiteral("Clear Recent Sessions"))) hasClr = true; }
        QVERIFY2(iB >= 0 && iA > iB && hasClr && actA != nullptr, "Recent Sessions must order wsB then wsA with Clear action");
        cfg.loadConfig(); QVERIFY2(cfg.recentSessions().size() >= 2 && cfg.recentSessions().at(0) == cB && cfg.recentSessions().contains(cA), qPrintable(cfg.recentSessions().join(",")));
        gridlock::ui::MainWindow freshMw; auto* freshRm = freshMw.findChild<QMenu*>(QStringLiteral("menuRecentSessions"));
        QVERIFY2(freshRm && freshRm->actions().size() >= 2 && freshRm->actions().at(0)->data().toString() == cB, "Fresh MainWindow must reload Recent Sessions on startup");
        actA->trigger(); QApplication::processEvents(); QCOMPARE(QFileInfo(pe->rootPath()).canonicalFilePath(), cA);
    }
    {
        QTemporaryDir iconDir; QVERIFY(iconDir.isValid());
        for (const QString& d : {QStringLiteral("src"), QStringLiteral("tests"), QStringLiteral("scripts"), QStringLiteral("docs")}) QDir(iconDir.path()).mkpath(d);
        for (const QString& f : {QStringLiteral("Parameters.cpp"), QStringLiteral("Parameters.hpp"), QStringLiteral("run.sh"), QStringLiteral("README.md"), QStringLiteral("meson.build"), QStringLiteral("Parameters.o"), QStringLiteral("Parameters.d"), QStringLiteral("config.toml"), QStringLiteral("notes.unknown")}) {
            QFile fh(QDir(iconDir.path()).filePath(f)); QVERIFY(fh.open(QIODevice::WriteOnly)); fh.write("// sample\n");
        }
        gridlock::ui::FileIconProvider ip;
        const QImage cppImg = ip.icon(QFileInfo(QDir(iconDir.path()).filePath(QStringLiteral("Parameters.cpp")))).pixmap(16, 16).toImage();
        const QImage hppImg = ip.icon(QFileInfo(QDir(iconDir.path()).filePath(QStringLiteral("Parameters.hpp")))).pixmap(16, 16).toImage();
        const QImage shImg = ip.icon(QFileInfo(QDir(iconDir.path()).filePath(QStringLiteral("run.sh")))).pixmap(16, 16).toImage();
        const QImage buildImg = ip.icon(QFileInfo(QDir(iconDir.path()).filePath(QStringLiteral("meson.build")))).pixmap(16, 16).toImage();
        const QImage genImg = ip.icon(QFileInfo(QDir(iconDir.path()).filePath(QStringLiteral("notes.unknown")))).pixmap(16, 16).toImage();
        QVERIFY2(cppImg != hppImg && shImg != genImg && buildImg != genImg && shImg != buildImg, "C++, header, shell, and build files must have distinct non-generic vector icons");
        QVERIFY2(gridlock::ui::FileIconProvider::isBuildArtifactFile(QFileInfo(QDir(iconDir.path()).filePath(QStringLiteral("Parameters.o")))) && !gridlock::ui::FileIconProvider::isBuildArtifactFile(QFileInfo(QDir(iconDir.path()).filePath(QStringLiteral("Parameters.cpp")))), "Artifact detection");
    { gridlock::ui::ProjectExplorerWidget peVerify; peVerify.resize(280, 460); peVerify.setRootPath(QDir::tempPath()); peVerify.show(); QApplication::processEvents();
      auto* tv = peVerify.findChild<QTreeView*>(); QVERIFY2(tv && !QFontInfo(tv->font()).fixedPitch(), "ProjectExplorerWidget tree must use proportional UI font"); }
    }
    {
        gridlock::ui::TerminalDockWidget term(QStringLiteral("Terminal")); term.resize(600, 220); term.show(); QApplication::processEvents();
        QGuiApplication::clipboard()->setText(QStringLiteral("echo GRIDLOCK_TERM_CLIP"));
        std::unique_ptr<QMenu> ctx(term.createContextMenu(&term)); QStringList actTexts;
        for (QAction* a : ctx->actions()) if (!a->isSeparator()) actTexts.append(a->text());
        QVERIFY2(actTexts.contains(QStringLiteral("Copy")) && actTexts.contains(QStringLiteral("Paste")) && actTexts.contains(QStringLiteral("Select All")) && actTexts.contains(QStringLiteral("Clear Terminal")), qPrintable(actTexts.join(",")));
        QKeyEvent ovV(QEvent::ShortcutOverride, Qt::Key_V, Qt::ControlModifier); QApplication::sendEvent(&term, &ovV); QVERIFY(ovV.isAccepted());
        QKeyEvent pasteEv(QEvent::KeyPress, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier); QApplication::sendEvent(&term, &pasteEv); QCOMPARE(term.lastPastedText(), QStringLiteral("echo GRIDLOCK_TERM_CLIP"));
        QGuiApplication::clipboard()->setText(QStringLiteral("echo CTRL_V_PASTE"));
        QKeyEvent pasteEv2(QEvent::KeyPress, Qt::Key_V, Qt::ControlModifier); QApplication::sendEvent(&term, &pasteEv2); QCOMPARE(term.lastPastedText(), QStringLiteral("echo CTRL_V_PASTE"));
        term.sendCommand(QStringLiteral("echo GRIDLOCK_COPY_TOKEN")); QTRY_VERIFY_WITH_TIMEOUT(([&]() { term.selectAllText(); return term.hasSelection(); })(), 1000);
        term.selectAllText(); QGuiApplication::clipboard()->clear();
        QKeyEvent copyEv(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier); QApplication::sendEvent(&term, &copyEv); QVERIFY2(!term.hasSelection() || !QGuiApplication::clipboard()->text().isEmpty(), "Ctrl+Shift+C copy");
        QGuiApplication::clipboard()->clear();
        QKeyEvent smartCopyEv(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier); QApplication::sendEvent(&term, &smartCopyEv); QVERIFY2(!term.hasSelection() || !QGuiApplication::clipboard()->text().isEmpty(), "Smart Ctrl+C copy");
        QAction* clearAct = nullptr; for (QAction* a : ctx->actions()) if (a->text() == QStringLiteral("Clear Terminal")) clearAct = a;
        QVERIFY(clearAct != nullptr && term.shellPid() > 0); term.activateWindow(); clearAct->trigger(); QTRY_VERIFY_WITH_TIMEOUT(([&]() { term.selectAllText(); QGuiApplication::clipboard()->clear(); QApplication::sendEvent(&term, &copyEv); return term.lastClearSentFormFeed() && !QGuiApplication::clipboard()->text().contains(QStringLiteral("GRIDLOCK_COPY_TOKEN")); })(), 1000);
        QVERIFY2(term.lastClearSentFormFeed() && term.shellPid() > 0 && QApplication::focusWidget() && (QApplication::focusWidget() == &term || term.isAncestorOf(QApplication::focusWidget())), "Clear Terminal must send Ctrl+L (\\x0c) and retain focus");
    }
    // 12. Switch to unbuilt C++ workspace (no ELF binary) and verify symbols, strings, disassembly, and #addressNavBar are completely cleared.
    QVERIFY2(mw.switchWorkspaceDirectory(unbuiltDir.path()), "Switching to unbuilt workspace must succeed");
    auto* disasm = mw.findChild<gridlock::ui::DisassemblyView*>(); auto* navBar = mw.findChild<QWidget*>(QStringLiteral("addressNavBar"));
    QVERIFY2(pe->symbolCount() == 0 && pe->stringCount() == 0 && !pe->isSymbolsMode() && !pe->isStringsMode(), "Unbuilt workspace must have 0 symbols and 0 strings");
    QVERIFY2(disasm && disasm->basicBlockCount() == 0 && !disasm->decompiledPseudocode().contains(QStringLiteral("var_4h")) && !disasm->toPlainText().contains(QStringLiteral("0x00401120")), "Unbuilt workspace must clear DisassemblyView");
    for (QLabel* segLbl : navBar ? navBar->findChildren<QLabel*>() : QList<QLabel*>()) QVERIFY2(!segLbl->text().contains(QStringLiteral("0x401000")) && !segLbl->text().contains(QStringLiteral("0x401120")) && !segLbl->text().contains(QStringLiteral("0x402000")) && !segLbl->text().contains(QStringLiteral("0x404000")), qPrintable(segLbl->text()));
    cfg.saveDebuggerSettings(origDs); cfg.setWorkspace(savedRepoRoot);
}

void TestMainWindowUI::testGitDiffGutterAndDebuggerEngineSelector() {
    gridlock::ui::SourceCodeView srcView;
    const QString sampleDiff = QStringLiteral("@@ -3,0 +4,2 @@\n+int a1 = 1;\n+int a2 = 2;\n@@ -10,1 +12,1 @@\n-int o = 0;\n+int n = 1;\n@@ -18,2 +20,0 @@\n-int r1 = 0;\n-int r2 = 0;\n");
    srcView.setGitLineStates(gridlock::ui::SourceCodeView::parseUnifiedGitDiff(sampleDiff));
    QVERIFY2(srcView.gitLineState(4) == gridlock::ui::SourceCodeView::GitLineState::Added && srcView.gitLineState(5) == gridlock::ui::SourceCodeView::GitLineState::Added && srcView.gitLineState(12) == gridlock::ui::SourceCodeView::GitLineState::Modified && srcView.gitLineState(20) == gridlock::ui::SourceCodeView::GitLineState::Deleted && srcView.gitLineState(1) == gridlock::ui::SourceCodeView::GitLineState::Unchanged, "parseUnifiedGitDiff states");
    gridlock::ui::DebuggerSettingsPage dlg; auto* combo = dlg.findChild<QComboBox*>(QStringLiteral("debuggerEngineCombo")); auto& cfg = gridlock::core::ConfigManager::instance();
    QVERIFY(combo && combo->findData(QStringLiteral("gdb")) >= 0 && combo->findData(QStringLiteral("lldb-dap")) >= 0 && combo->findData(QStringLiteral("cuda-gdb")) >= 0 && combo->findData(QStringLiteral("rocgdb")) >= 0);
    cfg.setDebuggerEngine(QStringLiteral("rocgdb")); QCOMPARE(cfg.debuggerEngine(), QStringLiteral("rocgdb")); combo->setCurrentIndex(combo->findData(QStringLiteral("rocgdb"))); QVERIFY(dlg.findChildren<QLineEdit*>().size() >= 3); combo->setCurrentIndex(combo->findData(QStringLiteral("gdb"))); cfg.setDebuggerEngine(QStringLiteral("gdb")); QCOMPARE(cfg.debuggerEngine(), QStringLiteral("gdb"));
    QTemporaryDir gitDir; QVERIFY(gitDir.isValid());
    auto runGit = [&](const QStringList& args) -> bool { QProcess p; p.setWorkingDirectory(gitDir.path()); p.start(QStringLiteral("git"), args); return p.waitForFinished(4000) && p.exitCode() == 0; };
    const QString solverPath = gitDir.filePath(QStringLiteral("solver.cpp"));
    { QFile f(solverPath); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("int a = 1;\nint b = 2;\nint c = 3;\nint d = 4;\n"); }
    QVERIFY(runGit({QStringLiteral("init"), QStringLiteral("-q")}) && runGit({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@gridlock.dev")}) && runGit({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("T")}) && runGit({QStringLiteral("add"), QStringLiteral("solver.cpp")}) && runGit({QStringLiteral("commit"), QStringLiteral("-q"), QStringLiteral("-m"), QStringLiteral("init")}));
    gridlock::ui::MainWindow mw; auto* tabMgr = mw.editorTabManager(); QVERIFY(tabMgr != nullptr); tabMgr->clearAllTabs(); QVERIFY(tabMgr->openFile(solverPath) != nullptr); auto* ed = tabMgr->currentSourceCodeView(); QVERIFY(ed != nullptr); QCOMPARE(ed->gitLineState(2), gridlock::ui::SourceCodeView::GitLineState::Unchanged);
    { QTextCursor cur(ed->document()); cur.movePosition(QTextCursor::Start); cur.movePosition(QTextCursor::Down); cur.select(QTextCursor::LineUnderCursor); cur.insertText(QStringLiteral("int b = 99;")); cur.movePosition(QTextCursor::End); cur.insertText(QStringLiteral("int e = 5;\n")); }
    QTRY_VERIFY_WITH_TIMEOUT(ed->gitLineState(2) == gridlock::ui::SourceCodeView::GitLineState::Modified && ed->gitLineState(5) == gridlock::ui::SourceCodeView::GitLineState::Added, 2000);
    QVERIFY(ed->saveToFile() && ed->gitLineState(2) == gridlock::ui::SourceCodeView::GitLineState::Modified && ed->gitLineState(5) == gridlock::ui::SourceCodeView::GitLineState::Added);
    { QTextCursor cur(ed->document()); cur.movePosition(QTextCursor::Start); cur.select(QTextCursor::LineUnderCursor); cur.insertText(QStringLiteral("int a = 123;")); }
    QVERIFY(tabMgr->isTabModified(0));
    auto readDisk = [&]() { QFile rf(solverPath); return rf.open(QIODevice::ReadOnly) ? QString::fromUtf8(rf.readAll()) : QString(); };
    auto checkDirtyClosePrompts = [&](gridlock::ui::EditorTabManager* mgr) -> bool {
        QMessageBox::StandardButton nextBtn = QMessageBox::Cancel; int prompts = 0;
        mgr->setUnsavedPromptHandler([&](const QString&) { ++prompts; return nextBtn; });
        if (mw.close() || mgr->count() != 1 || prompts != 1) return false;
        emit mgr->tabCloseRequested(0); if (mgr->count() != 1 || !mgr->isTabModified(0) || prompts != 2) return false;
        nextBtn = QMessageBox::Save; emit mgr->tabCloseRequested(0); if (mgr->count() != 0 || !readDisk().contains(QStringLiteral("123")) || prompts != 3) return false;
        if (!mgr->openFile(solverPath) || !mgr->currentSourceCodeView()) return false;
        { QTextCursor c2(mgr->currentSourceCodeView()->document()); c2.movePosition(QTextCursor::Start); c2.select(QTextCursor::LineUnderCursor); c2.insertText(QStringLiteral("int a = 777;")); }
        nextBtn = QMessageBox::Discard; emit mgr->tabCloseRequested(0); return mgr->count() == 0 && !readDisk().contains(QStringLiteral("777")) && prompts == 4;
    };
    QVERIFY(checkDirtyClosePrompts(tabMgr));
    auto colorAt = [](gridlock::ui::SourceCodeView& v, int blk, int col) -> QColor { const auto fmts = v.document()->findBlockByNumber(blk).layout()->formats(); for (int k = fmts.size() - 1; k >= 0; --k) if (col >= fmts[k].start && col < fmts[k].start + fmts[k].length) return fmts[k].format.foreground().color(); return QColor(); };
    auto checkMultiSyntaxAndRainbow = [&](gridlock::ui::SourceCodeView& v, gridlock::core::ConfigManager& c) -> bool {
        using Mode = gridlock::ui::SourceCodeView::LanguageMode; gridlock::ui::PreferencesDialog pd(&mw); pd.show();
        auto* rbChk = pd.findChild<QCheckBox*>(QStringLiteral("rainbowBracketsCheck")); auto* ddChk = pd.findChild<QCheckBox*>(QStringLiteral("dataDocHighlightingCheck"));
        if (!rbChk || !ddChk || !rbChk->isChecked() || !ddChk->isChecked()) return false;
        v.setCurrentFile(gitDir.filePath(QStringLiteral("c.toml"))); v.setSourceCode(QStringLiteral("[solver]\n# cmt\nk = true\n")); if (v.languageMode() != Mode::Toml || !colorAt(v, 0, 1).isValid() || colorAt(v, 0, 1) == colorAt(v, 1, 2)) return false;
        v.setCurrentFile(gitDir.filePath(QStringLiteral("j.yaml"))); v.setSourceCode(QStringLiteral("mpi:\n  n: 4 # cmt\n  a: *r\n")); if (v.languageMode() != Mode::Yaml || !colorAt(v, 0, 0).isValid() || colorAt(v, 0, 0) == colorAt(v, 1, 9)) return false;
        v.setCurrentFile(gitDir.filePath(QStringLiteral("r.md"))); v.setSourceCode(QStringLiteral("# H1\n```\nint x = 1;\n```\n[l](u)\n")); if (v.languageMode() != Mode::Markdown || !colorAt(v, 0, 2).isValid() || !colorAt(v, 2, 0).isValid()) return false;
        v.setCurrentFile(gitDir.filePath(QStringLiteral("d.csv"))); v.setSourceCode(QStringLiteral("\"a,b\",c\n")); if (v.languageMode() != Mode::Csv || colorAt(v, 0, 1) != colorAt(v, 0, 3) || colorAt(v, 0, 1) == colorAt(v, 0, 6)) return false;
        if (!tabMgr->openFile(solverPath) || !tabMgr->currentSourceCodeView()) return false;
        auto* tv = tabMgr->currentSourceCodeView(); const QString rbCode = QStringLiteral("if (a[0] + (b * {1})) { auto s = \"string (ignored)\"; } // comment (ignored)\n");
        tv->setSourceCode(rbCode); tv->setCurrentFile(solverPath);
        const QColor d0 = colorAt(*tv, 0, 3), d1 = colorAt(*tv, 0, 5), d2 = colorAt(*tv, 0, 16);
        if (!d0.isValid() || d0 == d1 || d1 == d2 || colorAt(*tv, 0, rbCode.indexOf(QStringLiteral("(ignored)"))) == d0 || colorAt(*tv, 0, rbCode.lastIndexOf(QStringLiteral("(ignored)"))) == d0) return false;
        rbChk->setChecked(false); ddChk->setChecked(false); QMetaObject::invokeMethod(&pd, "apply", Qt::DirectConnection);
        const bool offOk = !c.rainbowBracketsEnabled() && !c.dataDocHighlightingEnabled() && colorAt(*tv, 0, 3) != d0;
        rbChk->setChecked(true); ddChk->setChecked(true); QMetaObject::invokeMethod(&pd, "apply", Qt::DirectConnection);
        return offOk && colorAt(*tv, 0, 3) == d0 && mw.close();
    };
    QVERIFY(checkMultiSyntaxAndRainbow(srcView, cfg));
}

void TestMainWindowUI::testSplitEditorQSplitterAndInlineFindBar() {
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString cppPath = dir.filePath(QStringLiteral("split_demo.cpp")), hppPath = dir.filePath(QStringLiteral("split_demo.hpp"));
    QString body = QStringLiteral("int alpha = 1;\nint ALPHA = 2;\nint alpha_tail = 3;\n");
    for (int i = 0; i < 80; ++i) body += QStringLiteral("int line_%1 = %1;\n").arg(i);
    { QFile fc(cppPath); QVERIFY(fc.open(QIODevice::WriteOnly)); fc.write(body.toUtf8());
      QFile fh(hppPath); QVERIFY(fh.open(QIODevice::WriteOnly)); fh.write((QStringLiteral("#pragma once\n") + body).toUtf8()); }

    auto& mw = gridlock::tests::acquireSharedMainWindow(1600, 900); mw.show(); QVERIFY(QTest::qWaitForWindowExposed(&mw)); QT_WARNING_PUSH QT_WARNING_DISABLE_DEPRECATED QApplication::setActiveWindow(&mw); QT_WARNING_POP QApplication::processEvents();
    auto* tabMgr = mw.editorTabManager(); auto* seekBar = mw.findChild<QLineEdit*>(QStringLiteral("cutterSeekBar"));
    QVERIFY(tabMgr != nullptr && seekBar != nullptr); tabMgr->clearAllTabs();
    auto* primaryView = tabMgr->openFile(cppPath); QVERIFY(primaryView != nullptr); QApplication::processEvents();

    tabMgr->splitEditor(Qt::Horizontal); QApplication::processEvents();
    auto* splitter = tabMgr->editorSplitter(); auto* leftTabs = tabMgr->primaryTabWidget();
    auto* rightTabs = tabMgr->secondaryTabWidget(); auto* secView = tabMgr->secondaryEditorView();
    QVERIFY(splitter && leftTabs && rightTabs && secView && tabMgr->isSplitActive() && leftTabs->isVisible() && rightTabs->isVisible());
    const QRect leftGeom = leftTabs->geometry(), rightGeom = rightTabs->geometry();
    QVERIFY(leftGeom.width() >= 140 && rightGeom.width() >= 140 && leftGeom.right() <= rightGeom.left());
    QVERIFY(primaryView->verticalScrollBar()->isVisible() && secView->verticalScrollBar()->isVisible());

    secView->setFocus(); QApplication::processEvents(); QCOMPARE(tabMgr->currentSourceCodeView(), secView);
    QSignalSpy bpSpy(tabMgr, &gridlock::ui::EditorTabManager::breakpointToggled);
    secView->toggleBreakpoint(2); QCOMPARE(bpSpy.count(), 1);
    { QTextCursor cur(secView->document()); cur.movePosition(QTextCursor::End); cur.insertText(QStringLiteral("// split edit\n")); }
    QVERIFY(tabMgr->hasModifiedTabs() && tabMgr->saveAllModifiedTabs() >= 1 && !tabMgr->hasModifiedTabs());
    tabMgr->closeSplit(); QApplication::processEvents();
    QVERIFY(!tabMgr->isSplitActive() && !rightTabs->isVisible() && leftTabs->width() >= tabMgr->width() - 4);

    primaryView->setFocus(); QApplication::processEvents();
    QTest::keyClick(primaryView, Qt::Key_F, Qt::ControlModifier); QApplication::processEvents();
    auto* findBar = primaryView->findBar();
    QVERIFY(findBar != nullptr && findBar->isVisible() && findBar->findEdit()->hasFocus() && !seekBar->hasFocus());
    findBar->setSearchText(QStringLiteral("alpha")); QApplication::processEvents();
    QCOMPARE(findBar->matchCount(), 3); QCOMPARE(findBar->currentMatchIndex(), 0);
    QTest::keyClick(findBar->findEdit(), Qt::Key_Return); QCOMPARE(findBar->currentMatchIndex(), 1);
    QTest::keyClick(findBar->findEdit(), Qt::Key_Return, Qt::ShiftModifier); QCOMPARE(findBar->currentMatchIndex(), 0);
    findBar->setCaseSensitive(true); QCOMPARE(findBar->matchCount(), 2);
    QTest::keyClick(findBar->findEdit(), Qt::Key_Escape); QApplication::processEvents();
    QVERIFY(!findBar->isVisible() && primaryView->hasFocus() && !seekBar->hasFocus());
    QTest::keyClick(primaryView, Qt::Key_G, Qt::ControlModifier); QApplication::processEvents();
    QVERIFY(seekBar->hasFocus());

    if (auto* gdbConsole = mw.findChild<gridlock::ui::GdbConsoleWidget*>()) {
        if (auto* bottomTabs = mw.findChild<QTabWidget*>(QStringLiteral("BottomConsoleTabs"))) bottomTabs->setCurrentWidget(gdbConsole);
        gdbConsole->commandEdit()->setFocus(); QApplication::processEvents();
        QTest::keyClick(gdbConsole->commandEdit(), Qt::Key_F, Qt::ControlModifier); QApplication::processEvents();
        QVERIFY(gdbConsole->findBar() && gdbConsole->findBar()->isVisible() && !seekBar->hasFocus());
        gdbConsole->findBar()->closeBar();
    }
}

void TestMainWindowUI::testFontMetricControlHeightsAndScreenClamping() {
    const QFont origFont = QApplication::font();
    QFont bigFont = origFont; bigFont.setPointSize(20); QApplication::setFont(bigFont);
    gridlock::ui::dialogs::ProjectWizard wizard;
    auto* wizName = wizard.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"));
    auto* wizScroll = wizard.findChild<QScrollArea*>(QStringLiteral("wizardMpiScrollArea"));
    QVERIFY(wizName && wizName->minimumHeight() >= std::max(24, wizard.fontMetrics().height() + 8) && wizName->minimumHeight() > 26 && wizScroll && wizScroll->widgetResizable());
    gridlock::ui::PreferencesDialog prefs;
    for (QScrollArea* sa : prefs.findChildren<QScrollArea*>()) QCOMPARE(sa->horizontalScrollBarPolicy(), Qt::ScrollBarAsNeeded);
    const QRect screen1366(0, 0, 1366, 768);
    gridlock::ui::ArrayPlotDialog plotDlg; plotDlg.move(900, 500); plotDlg.clampToAvailableGeometry(screen1366);
    auto* exprEdit = plotDlg.findChild<QLineEdit*>(QStringLiteral("arrayPlotExprEdit"));
    QVERIFY(exprEdit && exprEdit->minimumHeight() >= std::max(24, plotDlg.fontMetrics().height() + 8) && screen1366.contains(plotDlg.geometry()));
    gridlock::ui::PointerGraphDialog ptrDlg; ptrDlg.move(800, 450); ptrDlg.clampToAvailableGeometry(screen1366);
    QVERIFY(ptrDlg.rootInputEdit() && ptrDlg.rootInputEdit()->minimumHeight() >= std::max(24, ptrDlg.fontMetrics().height() + 8) && screen1366.contains(ptrDlg.geometry()));
    gridlock::ui::LspCompletionPopup popup;
    QVector<gridlock::core::ClangdLspClient::LspCompletionItem> items;
    for (int i = 0; i < 6; ++i) items.append({QStringLiteral("rank_%1").arg(i), QStringLiteral("rank_%1").arg(i), QStringLiteral("Variable"), QStringLiteral("int")});
    popup.setItems(items);
    const QRect clamped = popup.clampGeometryToScreen(QPoint(1260, 730), 320, screen1366, 30);
    QVERIFY(screen1366.contains(clamped) && clamped.bottom() < 730);
    QApplication::setFont(origFont);
}

void TestMainWindowUI::testMultiTabSplitExecutionPcGhostsBreakpointsAndThemeSync() {
    QTemporaryDir tmp; QVERIFY(tmp.isValid());
    const QString fileA = tmp.filePath(QStringLiteral("fileA.cpp")), fileB = tmp.filePath(QStringLiteral("fileB.cpp"));
    for (const QString& p : {fileA, fileB}) { QFile f(p); QVERIFY(f.open(QIODevice::WriteOnly)); f.write("int main() {\n  int step = 42;\n  return step;\n}\n"); }
    auto& mw = gridlock::tests::acquireSharedMainWindow(); auto* tabMgr = mw.editorTabManager(); QVERIFY(tabMgr != nullptr);
    auto* viewB = tabMgr->openFile(fileB); auto* viewA = tabMgr->openFile(fileA); QVERIFY(viewA && viewB);
    tabMgr->splitEditor(Qt::Horizontal); auto* splitA = tabMgr->secondaryEditorView();
    QVERIFY(splitA != nullptr && tabMgr->viewsForFile(fileA).size() == 2);
    viewB->highlightExecutionLine(2); viewA->highlightExecutionLine(2); splitA->highlightExecutionLine(2);
    QVERIFY(viewB->executionLine() == 2 && viewA->executionLine() == 2 && splitA->executionLine() == 2);
    viewA->toggleBreakpoint(3); QVERIFY(viewA->hasBreakpoint(3) && splitA->hasBreakpoint(3));
    tabMgr->setInlineVariableValues({{QStringLiteral("step"), QStringLiteral("42")}});
    tabMgr->mergeInlineVariableValue(QStringLiteral("mesh.step"), QStringLiteral("99"));
    QVERIFY(viewA->inlineGhostTextForLine(2).contains(QStringLiteral("42")) && splitA->inlineGhostTextForLine(2).contains(QStringLiteral("42")));
    tabMgr->clearAllExecutionLines();
    QVERIFY(viewB->executionLine() == -1 && viewA->executionLine() == -1 && splitA->executionLine() == -1);
}

void TestMainWindowUI::testWizardPortAttachValidationClangdRestartAndSpackError() {
    auto& cfg = gridlock::core::ConfigManager::instance();
    const QString origWs = cfg.workspacePath(), origClangd = cfg.globalClangdPath();
    const auto origDs = cfg.debuggerSettings(); const auto origHs = cfg.hpcSettings();
    const auto origSl = cfg.slurmSettings(); const auto origTs = cfg.terminalSettings();
    struct CfgGuard {
        gridlock::core::ConfigManager& c; QString ws, cd; gridlock::core::DebuggerSettings ds;
        gridlock::core::HpcSettings hs; gridlock::core::SlurmSettings sl; gridlock::core::TerminalSettings ts;
        ~CfgGuard() { c.setWorkspace(ws); c.setGlobalClangdPath(cd); c.saveDebuggerSettings(ds); c.saveHpcSettings(hs); c.saveSlurmSettings(sl); c.saveTerminalSettings(ts); }
    } guard{cfg, origWs, origClangd, origDs, origHs, origSl, origTs};

    QTemporaryDir tmpWs; QVERIFY(tmpWs.isValid());
    auto customDs = origDs; customDs.mpiExecutable = QStringLiteral("/opt/custom_mpi/bin/mpirun"); cfg.saveDebuggerSettings(customDs);
    gridlock::ui::dialogs::ProjectWizard wiz;
    auto* wsEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardWorkspaceDirEdit")); auto* nameEdit = wiz.findChild<QLineEdit*>(QStringLiteral("wizardProjectNameEdit"));
    auto* ranksSpin = wiz.findChild<QSpinBox*>(QStringLiteral("wizardRanksSpin")); auto* valLbl = wiz.findChild<QLabel*>(QStringLiteral("wizardWorkspaceValidationLabel"));
    QVERIFY(wsEdit && nameEdit && ranksSpin && valLbl && ranksSpin->maximum() == 1024);
    wsEdit->clear(); QVERIFY(!wiz.validateCurrentPage() && !valLbl->text().isEmpty());
    nameEdit->setText(QStringLiteral("HydroSolver")); wsEdit->setText(tmpWs.path()); ranksSpin->setValue(512);
    QVERIFY(wiz.validateCurrentPage()); wiz.accept(); QVERIFY(gridlock::core::ProjectScaffolder::scaffoldProject(wiz.scaffoldSpec()).success);
    QVERIFY(cfg.loadProjectSettings().projectName == QStringLiteral("HydroSolver") && cfg.loadProjectSettings().mpiRanks == 512 && cfg.debuggerSettings().mpiExecutable == QStringLiteral("/opt/custom_mpi/bin/mpirun"));

    gridlock::ui::ProjectSettingsDialog psDlg; auto* psRanks = psDlg.findChild<QSpinBox*>(QStringLiteral("mpiRanksSpin"));
    QVERIFY(psRanks && psRanks->maximum() == 1024);

    gridlock::ui::AttachProcessDialog attachDlg;
    auto* procTree = attachDlg.findChild<QTreeWidget*>(QStringLiteral("attachProcessTree")); auto* procTable = attachDlg.findChild<QTableWidget*>(QStringLiteral("attachProcessTable")); auto* attachBtn = attachDlg.findChild<QPushButton*>(QStringLiteral("attachSelectedBtn"));
    QVERIFY(procTree && procTable && attachBtn);
    attachDlg.setRemoteTargetTabActive(false); procTree->clearSelection(); procTable->clearSelection(); QApplication::processEvents();
    QVERIFY(!attachBtn->isEnabled());
    if (procTree->topLevelItemCount() > 0) { procTree->topLevelItem(0)->setSelected(true); QApplication::processEvents(); QVERIFY(attachBtn->isEnabled()); }
    attachDlg.filterProcesses(QStringLiteral("__no_matching_process_99999__")); QVERIFY(!attachBtn->isEnabled());

    auto hsValid = origHs; hsValid.baseGdbserverPort = 2345; cfg.saveHpcSettings(hsValid);
    gridlock::ui::PreferencesDialog prefs;
    auto* portSpin = prefs.findChild<QSpinBox*>(QStringLiteral("baseGdbserverPortSpin")); auto* portValLbl = prefs.findChild<QLabel*>(QStringLiteral("baseGdbserverPortValidationLabel"));
    auto* defRanksSpin = prefs.findChild<QSpinBox*>(QStringLiteral("defaultRanksSpin")); auto* clangdEdit = prefs.findChild<QLineEdit*>(QStringLiteral("debuggerClangdPathEdit"));
    auto* shellEdit = prefs.findChild<QLineEdit*>(QStringLiteral("terminalShellPathEdit")); auto* shellNotice = prefs.findChild<QLabel*>(QStringLiteral("terminalShellRestartNoticeLabel"));
    QVERIFY(portSpin && portValLbl && defRanksSpin && clangdEdit && shellEdit && shellNotice);
    const int beforeRestarts = gridlock::core::ClangdLspClient::instance().restartCount();
    portSpin->setValue(65000); defRanksSpin->setValue(600); clangdEdit->setText(origClangd + QStringLiteral("_updated")); shellEdit->setText(QStringLiteral("/bin/zsh"));
    prefs.apply();
    QVERIFY(!portValLbl->text().isEmpty() && cfg.hpcSettings().baseGdbserverPort == 2345 && gridlock::core::ClangdLspClient::instance().restartCount() > beforeRestarts && !shellNotice->isHidden());

    auto slBad = origSl; slBad.spackRoot = tmpWs.filePath(QStringLiteral("missing_spack_dir")); cfg.saveSlurmSettings(slBad);
    gridlock::core::LocalSlurmBackend slurmBackend; gridlock::ui::SpackManager spackMgr(&slurmBackend);
    auto* fetchBtn = spackMgr.findChild<QPushButton*>(QStringLiteral("spackFetchButton")); auto* statusLbl = spackMgr.findChild<QLabel*>(QStringLiteral("status")); auto* spackConsole = spackMgr.findChild<QPlainTextEdit*>(QStringLiteral("spackConsoleEdit"));
    QVERIFY(fetchBtn && statusLbl && spackConsole); spackMgr.onFetchPackages();
    QTRY_VERIFY_WITH_TIMEOUT(fetchBtn->isEnabled() && statusLbl->text() == QStringLiteral("Error"), 3000);
    QVERIFY(spackConsole->toPlainText().contains(QStringLiteral("[ERR] spack find failed:")));
}

void TestMainWindowUI::testBreakpointDialogLightThemeAndNoButtonOverlap() {
    gridlock::tests::releaseSharedMainWindow();
    auto& tm = gridlock::core::managers::ThemeManager::instance(); const QString origTheme = tm.activeThemeId();
    struct ThemeGuard { gridlock::core::managers::ThemeManager& m; QString id; ~ThemeGuard() { m.applyTheme(id, false); } } tg{tm, origTheme};
    tm.applyTheme(QStringLiteral("daylight_light"), false);

    gridlock::ui::ConditionalBreakpointDialog dlg(QStringLiteral("rank == 0"));
    dlg.setTargetLineContext(42, QStringLiteral("MPI_Send(&buf, 1, MPI_INT, 1, 0, MPI_COMM_WORLD);"));
    dlg.setIgnoreCount(3); dlg.setLogMessage(QStringLiteral("iter={i} norm={res}"));
    dlg.setCommands({QStringLiteral("silent"), QStringLiteral("bt 3"), QStringLiteral("continue")});
    dlg.adjustSize(); dlg.show(); QApplication::processEvents();

    const QString shotDir = QDir(QStringLiteral("builddir")).exists() ? QStringLiteral("builddir/test_screenshots") : QStringLiteral("test_screenshots");
    QDir().mkpath(shotDir);
    const QImage lightImg = dlg.grab().toImage();
    QVERIFY(lightImg.save(QDir(shotDir).filePath(QStringLiteral("breakpoint_dialog_light.png"))));
    const QColor bgSample = lightImg.pixelColor(dlg.width() / 2, 18);
    const int bgLum = (299 * bgSample.red() + 587 * bgSample.green() + 114 * bgSample.blue()) / 1000;
    auto relLum = [](const QColor& c) {
        auto ch = [](double v) { v /= 255.0; return (v <= 0.03928) ? (v / 12.92) : std::pow((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * ch(c.red()) + 0.7152 * ch(c.green()) + 0.0722 * ch(c.blue());
    };
    const auto lightPal = tm.paletteForTheme(QStringLiteral("daylight_light"));
    const double l1 = relLum(bgSample), l2 = relLum(QColor(lightPal.textHex)), contrast = (std::max(l1, l2) + 0.05) / (std::min(l1, l2) + 0.05);
    QVERIFY2(bgLum > 180 && contrast >= 4.5, qPrintable(QStringLiteral("bgLum=%1 contrast=%2").arg(bgLum).arg(contrast)));

    QList<QWidget*> inputs;
    for (auto* w : dlg.findChildren<QLineEdit*>()) inputs << w;
    for (auto* w : dlg.findChildren<QPlainTextEdit*>()) inputs << w;
    for (auto* w : dlg.findChildren<QComboBox*>()) inputs << w;
    for (auto* w : dlg.findChildren<QSpinBox*>()) inputs << w;
    for (auto* w : dlg.findChildren<QCheckBox*>()) inputs << w;
    for (auto* w : dlg.findChildren<QRadioButton*>()) inputs << w;
    for (const char* btnName : {"removeBreakpointBtn", "cancelBreakpointBtn", "doneBreakpointBtn"}) {
        auto* btn = dlg.findChild<QPushButton*>(QLatin1String(btnName)); QVERIFY(btn != nullptr); const QRect br = btn->geometry();
        for (QWidget* in : inputs) {
            if (!in->isVisibleTo(&dlg)) continue;
            const QRect ir(in->mapTo(&dlg, QPoint(0, 0)), in->size());
            QVERIFY2(!br.intersects(ir) && br.top() >= ir.bottom(), qPrintable(QStringLiteral("%1/%2").arg(btnName, in->objectName())));
        }
    }
    gridlock::ui::LspCompletionPopup popup(&dlg); popup.reloadStyle();
    QVERIFY(popup.styleSheet().contains(lightPal.canvasHex) && popup.styleSheet().contains(lightPal.textHex));
    tm.applyTheme(QStringLiteral("gridlock_slate"), false); dlg.reloadStyle(); dlg.adjustSize(); QApplication::processEvents();
    QVERIFY(dlg.grab().toImage().save(QDir(shotDir).filePath(QStringLiteral("breakpoint_dialog_dark.png"))));
}
